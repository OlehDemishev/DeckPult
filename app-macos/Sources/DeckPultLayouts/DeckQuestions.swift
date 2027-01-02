import DeckPultLink
import DeckPultProtocol
import Foundation
import os

/// A question of an agent that waits on this Mac, as the Claude Code plugin reports it (D-071). With answers it is the one
/// Claude's app shows at the end of a turn; without, it is only shown, with a key that opens the agent.
public struct ClaudeQuestion: Sendable, Equatable {
    public struct Answer: Sendable, Equatable {
        /// For the deck.
        public var text: String
        /// What Claude's button says; empty if `action` names one of its own buttons.
        public var label: String
        public var action: String

        public init(text: String, label: String, action: String) {
            self.text = text
            self.label = label
            self.action = action
        }
    }

    public var id: String
    /// "claude", "codex" or "antigravity".
    public var agent: String
    /// The agent's session id.
    public var sessionId: String
    public var project: String
    public var text: String
    /// None, or one or two in the order of Claude's buttons.
    public var answers: [Answer]

    var shownOnly: Bool { answers.isEmpty }

    public init(id: String, agent: String = "claude", sessionId: String, project: String, text: String, answers: [Answer]) {
        self.id = id
        self.agent = agent
        self.sessionId = sessionId
        self.project = project
        self.text = text
        self.answers = answers
    }

    init?(json: JSONValue) {
        guard let id = json["id"]?.stringValue, (1...23).contains(id.utf8.count),
              let session = json["sessionId"]?.stringValue, (1...128).contains(session.utf8.count),
              let text = json["text"]?.stringValue, !text.isEmpty,
              case .array(let list)? = json["answers"], list.count <= 2
        else { return nil }
        var answers: [Answer] = []
        for one in list {
            let answer = Answer(text: one["text"]?.stringValue ?? "", label: one["label"]?.stringValue ?? "",
                                action: one["action"]?.stringValue ?? "")
            guard !answer.text.isEmpty, answer.label.isEmpty != answer.action.isEmpty else { return nil }
            answers.append(answer)
        }
        self.init(id: id, agent: json["agent"]?.stringValue ?? "claude", sessionId: session, project: json["project"]?.stringValue ?? "", text: text, answers: answers)
    }
}

/// Claude's window: the one place that knows how to find a session there and press its buttons. Sessions go by the id
/// that Claude Code's hooks name.
@MainActor
public protocol ClaudeWindow: AnyObject {
    /// Whether questions wait: only then may the window be watched. `false` returns once nothing of it is left.
    func setWatching(_ on: Bool)
    /// The session whose conversation is proven to be in view; nil if none is, or it cannot be told.
    func sessionInView() async -> String?
    func canOpen(_ sessionId: String) async -> Bool
    func open(_ sessionId: String) async throws
    /// Presses the button of `answer`. Checks right before that this session is in view and that the box shows this
    /// question with these answers; throws without pressing anything if not.
    func press(_ answer: Int, of question: ClaudeQuestion) async throws
}

/// Shows Claude's questions on the decks and passes the answers on.
@MainActor
public final class DeckQuestions {
    /// The bundle whose per-app rule opens "the Claude page".
    public static let claudeBundleId = "com.anthropic.claudefordesktop"

    public struct Texts: Sendable {
        public var title, back, next, open, elsewhere, notSent, openApp: String

        public init(title: String, back: String, next: String, open: String, elsewhere: String, notSent: String,
                    openApp: String) {
            self.title = title
            self.back = back
            self.next = next
            self.open = open
            self.elsewhere = elsewhere
            self.notSent = notSent
            self.openApp = openApp
        }
    }

    private let registry: DeviceRegistry
    private let window: any ClaudeWindow
    /// Opens the app of an agent, for a question that is only shown.
    private let openAgent: @MainActor (_ agent: String) throws -> Void
    private let texts: Texts
    /// Pages on which a question opens by itself.
    private let pages: @MainActor (_ deviceId: String) -> [String]
    private let interval: Duration
    /// How long an answered question may stay in Claude before the deck says that the answer did not arrive.
    private let patience: Duration
    /// How long the window stays watched after the last question: the next one often follows at once.
    private let linger: Duration

    private var questions: [ClaudeQuestion] = []
    private var inView: String?
    private var openable: Set<String> = []
    /// Questions chosen with "next", by deck. They hold until another session comes into view.
    private var chosen: [String: String] = [:]
    /// The last answer to these questions was not passed on.
    private var failed: Set<String> = []
    /// Answered, waiting for the session to go on.
    private var answered: [String: ContinuousClock.Instant] = [:]
    private var busy = false
    private var sent: [String: DPQuestion] = [:]
    private var watch: Task<Void, Never>?
    private var rest: Task<Void, Never>?
    private var watching = false
    private var messages: Task<Void, Never>?

    private static let log = Logger(subsystem: "org.deckpult.app", category: "questions")

    public init(registry: DeviceRegistry, window: any ClaudeWindow, texts: Texts, interval: Duration = .seconds(1),
                patience: Duration = .seconds(6), linger: Duration = .seconds(5),
                openAgent: @escaping @MainActor (String) throws -> Void = { try AgentApp.open($0) },
                pages: @escaping @MainActor (_ deviceId: String) -> [String]) {
        self.registry = registry
        self.window = window
        self.texts = texts
        self.interval = interval
        self.patience = patience
        self.linger = linger
        self.openAgent = openAgent
        self.pages = pages
    }

    public func start() {
        guard messages == nil else { return }
        let events = registry.events()
        messages = Task { [weak self] in
            for await event in events {
                guard let self else { return }
                switch event {
                case .message(let message):
                    switch message.envelope.body {
                    case .questionAnswer(let answer): Task { await self.handle(answer, from: message.deviceId) }
                    case .layoutState:  // a deck (or its link) is new: it knows no question
                        sent[message.deviceId] = nil
                        send(to: message.deviceId)
                    default: break
                    }
                case .linkDown(let deviceId, _) where !registry.devices.contains { $0.id == deviceId }:
                    sent[deviceId] = nil
                    chosen[deviceId] = nil
                case .linkUp, .linkDown: break
                }
            }
        }
    }

    public func stop() {
        messages?.cancel()
        messages = nil
        watch?.cancel()
        watch = nil
        rest?.cancel()
        rest = nil
        setWatching(false)
    }

    private func setWatching(_ on: Bool) {
        guard on != watching else { return }
        watching = on
        window.setWatching(on)
    }

    /// Everything that waits now, oldest first.
    func set(_ list: [ClaudeQuestion]) {
        questions = list
        let ids = Set(list.map(\.id))
        failed.formIntersection(ids)
        answered = answered.filter { ids.contains($0.key) }
        chosen = chosen.filter { ids.contains($0.value) }
        guard !list.isEmpty else {
            watch?.cancel()
            watch = nil
            inView = nil
            sendAll()
            leaveWindow()
            return
        }
        // Without a deck that can show them, nobody needs Claude's window.
        updateWatching()
        guard watch == nil else {
            Task { await refresh() }
            return
        }
        // Claude does not say when another session comes into view.
        watch = Task { [weak self, interval] in
            while !Task.isCancelled {
                await self?.refresh()
                try? await Task.sleep(for: interval)
            }
        }
    }

    /// The key of the Claude tile: opens the question on this deck, whatever page it shows.
    func open(on deviceId: String) async {
        await refresh()
        send(to: deviceId, show: true)
    }

    private func updateWatching() {
        // A question that is only shown needs nothing of Claude's window.
        guard questions.contains(where: { !$0.shownOnly }) else { return leaveWindow() }
        rest?.cancel()
        rest = nil
        let shown = registry.devices.contains { !$0.firmwareMismatch && $0.hello.capabilities.questions }
        setWatching(shown && messages != nil)
    }

    /// Lets go of Claude's window a little later: the next question often follows at once.
    private func leaveWindow() {
        guard watching, rest == nil else { return }
        rest = Task { [weak self, linger] in
            try? await Task.sleep(for: linger)
            guard !Task.isCancelled, let self else { return }
            rest = nil
            setWatching(false)
        }
    }

    private func refresh() async {
        updateWatching()
        let view = watching ? await window.sessionInView() : nil
        var can: Set<String> = []
        for question in questions where !question.shownOnly {
            if await window.canOpen(question.sessionId) { can.insert(question.sessionId) }
        }
        if view != inView, view != nil { chosen.removeAll() }
        inView = view
        openable = can
        let now = ContinuousClock.now
        for (id, at) in answered where now - at > patience {
            answered[id] = nil
            failed.insert(id)
            // The deck waits for an answer: it takes the same question again.
            for (deck, question) in sent where question.id == id { sent[deck] = nil }
        }
        sendAll()
    }

    /// The deck's question: the one chosen there, else that of the session in view, else the oldest.
    private func current(for deviceId: String) -> ClaudeQuestion? {
        questions.first { $0.id == chosen[deviceId] }
            ?? questions.first { $0.sessionId == inView }
            ?? questions.first
    }

    private func sendAll() {
        for device in registry.devices { send(to: device.id) }
    }

    private func send(to deviceId: String, show: Bool = false) {
        guard let device = registry.devices.first(where: { $0.id == deviceId }), !device.firmwareMismatch,
              device.hello.capabilities.questions
        else { return }
        var message = DPQuestion()
        if let question = current(for: deviceId) {
            // An answer is on its way: the deck's keys rest until the question goes.
            if answered[question.id] != nil, sent[deviceId]?.id == question.id, !show { return }
            message = self.message(question, on: deviceId)
        }
        guard show || message != (sent[deviceId] ?? DPQuestion()) else { return }
        sent[deviceId] = message
        if show, !message.id.isEmpty { message.show = true }
        do {
            try registry.send(.question(message), to: deviceId)
        } catch {
            sent[deviceId] = nil
            Self.log.debug("cannot send a question to \(deviceId, privacy: .public): \(String(describing: error), privacy: .public)")
        }
    }

    private func message(_ question: ClaudeQuestion, on deviceId: String) -> DPQuestion {
        let here = question.sessionId == inView
        let place = (questions.firstIndex(of: question) ?? 0) + 1
        var from = [question.project]
        if failed.contains(question.id) {
            from = [texts.notSent]
        } else {
            if !here, !question.shownOnly { from.append(texts.elsewhere) }
            if questions.count > 1 { from.append("\(place)/\(questions.count)") }
        }
        return .with {
            $0.id = question.id
            // The panel's title names the agent: `texts.title` is Claude's.
            $0.title = Self.fit(["codex": "Codex", "antigravity": "Antigravity"][question.agent] ?? texts.title, 47)
            $0.source = Self.fit(from.filter { !$0.isEmpty }.joined(separator: " · "), 63)
            $0.text = Self.fit(question.text, 255)
            $0.back = Self.fit(texts.back, 47)
            if question.shownOnly {
                $0.open = Self.fit(texts.openApp, 47)
            } else if here {
                $0.answers = question.answers.map { Self.fit($0.text, 47) }
            } else if openable.contains(question.sessionId) {
                $0.open = Self.fit(texts.open, 47)
            }
            if questions.count > 1 { $0.next = Self.fit(texts.next, 47) }
            $0.pageIds = Array(pages(deviceId).filter { $0.utf8.count <= 23 }.prefix(4))
        }
    }

    private func handle(_ answer: DPQuestionAnswer, from deviceId: String) async {
        // A question that has gone meanwhile, or another one than the deck was last sent.
        guard let question = questions.first(where: { $0.id == answer.id }), let shown = sent[deviceId], shown.id == answer.id else {
            sent[deviceId] = nil
            send(to: deviceId)
            return
        }
        switch answer.action {
        case .first, .second:
            let index = answer.action == .first ? 0 : 1
            guard question.answers.indices.contains(index), shown.answers.count > index, !busy, answered[question.id] == nil else { return }
            busy = true
            defer { busy = false }
            answered[question.id] = .now
            failed.remove(question.id)
            do {
                try await window.press(index, of: question)
            } catch {
                Self.log.error("question not answered: \(String(describing: error), privacy: .public)")
                answered[question.id] = nil
                failed.insert(question.id)
                sent[deviceId] = nil
                await refresh()
            }
        case .open:
            guard !busy else { return }
            busy = true
            defer { busy = false }
            do {
                if question.shownOnly {
                    try openAgent(question.agent)
                } else {
                    try await window.open(question.sessionId)
                }
            } catch {
                Self.log.error("session not opened: \(String(describing: error), privacy: .public)")
                failed.insert(question.id)
            }
            chosen[deviceId] = question.id
            sent[deviceId] = nil
            await refresh()
        case .next:
            if let index = questions.firstIndex(of: question) { chosen[deviceId] = questions[(index + 1) % questions.count].id }
            sent[deviceId] = nil
            send(to: deviceId)
        default:
            break
        }
    }

    /// Cut to the deck's limit in bytes, with letters its fonts lack replaced or left out.
    static func fit(_ text: String, _ limit: Int) -> String {
        var clean = String.UnicodeScalarView()
        for scalar in text.precomposedStringWithCanonicalMapping.unicodeScalars {
            switch scalar.value {
            case 0x451: clean.append("е")
            case 0x401: clean.append("Е")
            case 0x20...0x7E, 0xA0...0xFF, 0x1E9E, 0x2BC, 0x404, 0x406, 0x407, 0x410...0x44F, 0x454, 0x456, 0x457, 0x490, 0x491,
                 0x2013, 0x2014, 0x2018...0x201A, 0x201C...0x201E, 0x2022, 0x2026, 0x20AC, 0x2116: clean.append(scalar)
            default: clean.append(" ")
            }
        }
        let words = String(clean).split(separator: " ").joined(separator: " ")
        guard words.utf8.count > limit else { return words }
        return words.prefix(utf8Bytes: limit - 3) + "…"
    }
}
