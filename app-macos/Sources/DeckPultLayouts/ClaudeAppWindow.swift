import AppKit
import ApplicationServices
import os

/// Claude's window as macOS accessibility shows it (docs/CLAUDE-QUESTIONS.md). Claude describes its page only in its
/// accessibility mode, which this class switches on while a question waits and off afterwards.
@MainActor
public final class ClaudeAppWindow: ClaudeWindow {
    enum Failure: String, Error {
        case notInView, sessionUnknown, linkNotOpened, boxNotFound, buttonOff, notPressed
    }

    private let access: ClaudeAccess

    /// `marker`: a file that says that the mode is on by us. It outlives a crash.
    public convenience init(marker: URL) {
        self.init(marker: marker, bundleId: DeckQuestions.claudeBundleId, sessions: ClaudeSessions())
    }

    /// For tests: a stand-in app and its session files.
    init(marker: URL, bundleId: String, sessions: ClaudeSessions) {
        access = ClaudeAccess(marker: marker, bundleId: bundleId, sessions: sessions)
    }

    /// Switches the mode off if an earlier run of DeckPult ended without doing so.
    public static func cleanUp(marker: URL) {
        let access = ClaudeAccess(marker: marker, bundleId: DeckQuestions.claudeBundleId, sessions: ClaudeSessions())
        access.queue.async { access.cleanUp() }
    }

    public func setWatching(_ on: Bool) {
        // Off waits: the app may be about to quit.
        if on { access.queue.async { [access] in access.watch() } } else { access.queue.sync { access.rest() } }
    }

    public func sessionInView() async -> String? {
        await access.run { $0.sessionInView()?.code }
    }

    public func canOpen(_ sessionId: String) async -> Bool {
        await access.run { $0.sessions.appId(of: sessionId) != nil }
    }

    public func open(_ sessionId: String) async throws {
        guard let id = await access.run({ $0.sessions.appId(of: sessionId) }),
              let url = URL(string: "claude://claude.ai/epitaxy/\(id)") else { throw Failure.sessionUnknown }
        guard NSWorkspace.shared.open(url) else { throw Failure.linkNotOpened }
        for _ in 0..<30 {
            if await sessionInView() == sessionId { return }
            try await Task.sleep(for: .milliseconds(100))
        }
        throw Failure.notInView
    }

    public func press(_ answer: Int, of question: ClaudeQuestion) async throws {
        if let failure = await access.run({ $0.press(answer, of: question) }) { throw failure }
    }
}

/// The calls into Claude's process, one after another on their own queue: a busy app must not stop DeckPult.
private final class ClaudeAccess: @unchecked Sendable {
    let queue = DispatchQueue(label: "org.deckpult.claude-window", qos: .userInitiated)
    // Everything below only on `queue`.
    let sessions: ClaudeSessions
    private let marker: URL
    private let bundleId: String
    private var watching = false
    /// The Claude process whose mode we switched on.
    private var ours: Owner?

    private static let mode = "AXManualAccessibility"
    private static let log = Logger(subsystem: "org.deckpult.app", category: "questions")

    struct Owner: Codable, Equatable { var pid: Int32; var started: Date }

    init(marker: URL, bundleId: String, sessions: ClaudeSessions) {
        self.marker = marker
        self.bundleId = bundleId
        self.sessions = sessions
    }

    func run<T: Sendable>(_ work: @escaping @Sendable (ClaudeAccess) -> T) async -> T {
        await withCheckedContinuation { done in queue.async { done.resume(returning: work(self)) } }
    }

    // MARK: Accessibility mode

    func watch() {
        watching = true
        cleanUp()
        _ = sessionInView()
    }

    func rest() {
        watching = false
        guard let owner = ours else { return }
        ours = nil
        switchOff(owner)
    }

    /// A marker without its run: that DeckPult ended before it could switch the mode off.
    func cleanUp() {
        guard ours == nil, let data = try? Data(contentsOf: marker) else { return }
        guard let owner = try? JSONDecoder().decode(Owner.self, from: data) else {
            try? FileManager.default.removeItem(at: marker)
            return
        }
        switchOff(owner)
    }

    private func switchOn(_ claude: Owner) {
        do {
            // First the marker: a crash right after must not leave the mode on unnoticed.
            try JSONEncoder().encode(claude).write(to: marker, options: .atomic)
        } catch {
            Self.log.error("cannot note that Claude's accessibility mode is on; it stays off")
            return
        }
        let result = AXUIElementSetAttributeValue(element(claude.pid), Self.mode as CFString, kCFBooleanTrue)
        // A time-out may still have switched it on.
        if result == .success || result == .cannotComplete {
            ours = claude
        } else {
            try? FileManager.default.removeItem(at: marker)
        }
        Self.log.info("accessibility mode of Claude on: \(result == .success, privacy: .public)")
    }

    private func switchOff(_ owner: Owner) {
        // Another Claude process never had it on. VoiceOver, started meanwhile, needs it.
        if owner == claude(), !NSWorkspace.shared.isVoiceOverEnabled {
            let result = AXUIElementSetAttributeValue(element(owner.pid), Self.mode as CFString, kCFBooleanFalse)
            Self.log.info("accessibility mode of Claude off: \(result == .success, privacy: .public)")
            // Keep the marker: the next question or start tries again.
            guard result == .success else { return }
        }
        try? FileManager.default.removeItem(at: marker)
    }

    // MARK: Reading

    /// The session whose page the front window shows. While watched, a Claude that describes no page gets its mode
    /// switched on; one that does so already was asked by somebody else, and stays as it is.
    func sessionInView() -> (app: String, code: String, page: AXUIElement)? {
        guard AXIsProcessTrusted(), let claude = claude() else { return nil }
        guard let window = frontWindow(claude.pid) else { return nil }
        guard let page = pages(in: window) else {
            if watching, ours != claude { switchOn(claude) }
            return nil
        }
        // Two sessions side by side: which one a button belongs to cannot be told.
        guard page.count == 1, let code = sessions.codeId(of: page[0].id) else { return nil }
        return (page[0].id, code, page[0].element)
    }

    func press(_ answer: Int, of question: ClaudeQuestion) -> ClaudeAppWindow.Failure? {
        guard let view = sessionInView(), view.code == question.sessionId else { return .notInView }
        var elements: [AXUIElement] = []
        guard let page = read(view.page, into: &elements, until: .now + .seconds(3)),
              let button = ClaudeBox.button(for: answer, of: question, in: page) else { return .boxNotFound }
        let target = elements[button.index]
        guard get(target, kAXEnabledAttribute) as? Bool ?? true else { return .buttonOff }
        // The page may have changed while it was read.
        guard let now = sessionInView(), now.app == view.app, name(of: target) == button.text else { return .notInView }
        return AXUIElementPerformAction(target, kAXPressAction as CFString) == .success ? nil : .notPressed
    }

    private func claude() -> Owner? {
        let running = NSRunningApplication.runningApplications(withBundleIdentifier: bundleId)
            .filter { !$0.isTerminated }
        guard running.count == 1, let started = running[0].launchDate else { return nil }
        return Owner(pid: running[0].processIdentifier, started: started)
    }

    private func element(_ pid: Int32) -> AXUIElement {
        let app = AXUIElementCreateApplication(pid)
        AXUIElementSetMessagingTimeout(app, 1)
        return app
    }

    private func frontWindow(_ pid: Int32) -> AXUIElement? {
        let app = element(pid)
        if let main = get(app, kAXMainWindowAttribute) { return (main as! AXUIElement) }
        let windows = get(app, kAXWindowsAttribute) as? [AXUIElement] ?? []
        return windows.count == 1 ? windows[0] : nil
    }

    /// The pages in the window that show a session. Nil: Claude describes no page at all.
    private func pages(in window: AXUIElement) -> [(id: String, element: AXUIElement)]? {
        var found: [(String, AXUIElement)] = [], any = false
        var queue = [(window, 0)]
        while let (element, depth) = queue.popLast() {
            if get(element, kAXRoleAttribute) as? String == "AXWebArea" {
                any = true
                let address = get(element, kAXURLAttribute)
                if let id = ClaudeSessions.appId(inAddress: (address as? URL)?.absoluteString ?? address as? String ?? "") {
                    found.append((id, element))
                    continue
                }
            }
            if depth < 25 { queue += (get(element, kAXChildrenAttribute) as? [AXUIElement] ?? []).map { ($0, depth + 1) } }
        }
        return any ? found : nil
    }

    /// The whole page, or nil if it takes too long.
    private func read(_ element: AXUIElement, into elements: inout [AXUIElement], until end: ContinuousClock.Instant,
                      depth: Int = 0) -> PageElement? {
        guard .now < end, depth < 200 else { return nil }
        var one = PageElement(role: get(element, kAXRoleAttribute) as? String ?? "", index: elements.count)
        elements.append(element)
        if one.role == kAXStaticTextRole {
            one.text = get(element, kAXValueAttribute) as? String ?? ""
            return one
        }
        if one.role == kAXButtonRole {
            one.text = name(of: element)
            return one
        }
        for child in get(element, kAXChildrenAttribute) as? [AXUIElement] ?? [] {
            guard let read = read(child, into: &elements, until: end, depth: depth + 1) else { return nil }
            one.children.append(read)
        }
        return one
    }

    private func name(of button: AXUIElement, depth: Int = 0) -> String {
        for attribute in [kAXTitleAttribute, kAXDescriptionAttribute, kAXValueAttribute] {
            if let text = get(button, attribute) as? String, !text.isEmpty { return text }
        }
        guard depth < 6 else { return "" }
        return (get(button, kAXChildrenAttribute) as? [AXUIElement] ?? []).map { name(of: $0, depth: depth + 1) }.joined()
    }

    private func get(_ element: AXUIElement, _ attribute: String) -> AnyObject? {
        var value: AnyObject?
        return AXUIElementCopyAttributeValue(element, attribute as CFString, &value) == .success ? value : nil
    }
}
