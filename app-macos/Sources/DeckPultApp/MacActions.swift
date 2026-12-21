import AppKit
import Darwin
import DeckPultLayouts
import Foundation
import os

/// Executes host-side actions on macOS using AppKit (`NSWorkspace`) and `Process`.
struct MacOSActionExecutor: HostActionExecutor {
    private static let log = Logger(subsystem: "org.deckpult.app", category: "actions")

    /// Longest time a widget's command or an AppleScript may take.
    private static let readTimeout: Duration = .seconds(10)

    private static let locator = AppLocator { NSWorkspace.shared.urlForApplication(withBundleIdentifier: $0) }

    func openApp(_ app: String, approved: Bool) async throws {
        let query = app.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !query.isEmpty else {
            throw HostActionError.executionFailed("empty application name")
        }
        try await MainActor.run {
            let workspace = NSWorkspace.shared
            // 1. If already running (matching bundle ID or localized name), activate it immediately.
            if let running = Self.running(query) {
                running.activate(options: [.activateAllWindows])
                if let url = running.bundleURL {
                    let cfg = NSWorkspace.OpenConfiguration()
                    cfg.activates = true
                    workspace.openApplication(at: url, configuration: cfg, completionHandler: nil)
                }
                return
            }

            // 2. Find it by path, bundle ID or name; one that is not installed needs approval.
            let url: URL
            switch Self.locator.locate(query) {
            case .installed(let found): url = found
            case .elsewhere(let found):
                guard approved else { throw HostActionError.notApproved }
                url = found
            case .missing:
                throw HostActionError.executionFailed("application not found: \(query)")
            }
            let cfg = NSWorkspace.OpenConfiguration()
            cfg.activates = true
            workspace.openApplication(at: url, configuration: cfg) { _, error in
                if let error {
                    Self.log.error("openApplication failed: \(error.localizedDescription, privacy: .public)")
                }
            }
        }
    }

    /// Whatever is running now: the approval is about starting the application at another time.
    func appNeedsApproval(_ app: String) async -> Bool {
        if case .elsewhere = Self.locator.locate(app) { true } else { false }
    }

    @MainActor
    private static func running(_ query: String) -> NSRunningApplication? {
        let lower = query.lowercased()
        return NSWorkspace.shared.runningApplications.first {
            $0.bundleIdentifier?.lowercased() == lower || $0.localizedName?.lowercased() == lower
        }
    }

    func openURL(_ url: URL) async throws {
        let opened = await MainActor.run {
            NSWorkspace.shared.open(url)
        }
        if !opened {
            throw HostActionError.executionFailed("cannot open URL")
        }
    }

    /// A key's command may run for as long as it needs; nobody reads its output.
    func runShell(_ command: String, workingDir: String?) async throws {
        _ = try await shell(command, workingDir: workingDir, capture: false, timeout: nil)
    }

    /// A widget's command: limited in time and output.
    func runShellOutput(_ command: String, workingDir: String?) async throws -> String {
        try await shell(command, workingDir: workingDir, capture: true, timeout: Self.readTimeout)
    }

    private func shell(_ command: String, workingDir: String?, capture: Bool, timeout: Duration?) async throws -> String {
        var folder: URL?
        if let workingDir, !workingDir.isEmpty {
            folder = URL(filePath: (workingDir as NSString).expandingTildeInPath, directoryHint: .isDirectory)
        }
        return try await run("/bin/zsh", ["-lc", command], workingDir: folder, capture: capture, timeout: timeout)
    }

    private func run(_ program: String, _ arguments: [String], workingDir: URL? = nil, capture: Bool = true,
                     timeout: Duration?) async throws -> String {
        let output = try await ProcessRunner.run(URL(filePath: program), arguments, workingDir: workingDir,
                                                 capture: capture, timeout: timeout)
        guard output.status == 0 else { throw HostActionError.executionFailed("exit code \(output.status)") }
        return output.text
    }

    func adjustVolume(deltaSteps: Int) async throws -> (percent: Int, muted: Bool) {
        let cur = await readMacVolume() ?? (50, false)
        let next = max(0, min(100, cur.percent + deltaSteps * 5))
        _ = try await runAppleScript("set volume output volume \(next) output muted false")
        return (next, false)
    }

    func toggleMute() async throws -> (percent: Int, muted: Bool) {
        let cur = await readMacVolume() ?? (50, false)
        let nextMuted = !cur.muted
        _ = try await runAppleScript("set volume output muted \(nextMuted ? "true" : "false")")
        return (cur.percent, nextMuted)
    }

    func readSystemMetric(_ source: String) async -> (text: String, progress: Float?)? {
        switch source {
        case "clock":
            let fmt = DateFormatter()
            fmt.dateFormat = "HH:mm"
            return (fmt.string(from: Date()), nil)

        case "cpu":
            var avg = [Double](repeating: 0, count: 3)
            guard getloadavg(&avg, 3) > 0 else { return nil }
            let cores = max(1, ProcessInfo.processInfo.activeProcessorCount)
            let ratio = min(1.0, max(0.0, avg[0] / Double(cores)))
            let pct = Int((ratio * 100.0).rounded())
            return ("\(pct)%", Float(ratio))

        case "memory":
            var stats = vm_statistics64()
            var count = mach_msg_type_number_t(MemoryLayout<vm_statistics64>.size / MemoryLayout<integer_t>.size)
            let kr = withUnsafeMutablePointer(to: &stats) { ptr in
                ptr.withMemoryRebound(to: integer_t.self, capacity: Int(count)) { intPtr in
                    host_statistics64(mach_host_self(), HOST_VM_INFO64, intPtr, &count)
                }
            }
            guard kr == KERN_SUCCESS else { return nil }
            var pageSize: vm_size_t = 0
            host_page_size(mach_host_self(), &pageSize)
            let used = UInt64(stats.active_count + stats.wire_count + stats.compressor_page_count) * UInt64(pageSize)
            let total = max(1, ProcessInfo.processInfo.physicalMemory)
            let ratio = min(1.0, max(0.0, Double(used) / Double(total)))
            let pct = Int((ratio * 100.0).rounded())
            return ("\(pct)%", Float(ratio))

        case "volume":
            guard let v = await readMacVolume() else { return nil }
            return (v.muted ? "Muted" : "\(v.percent)%", v.muted ? 0.0 : Float(v.percent) / 100.0)

        default:
            return nil
        }
    }

    private func readMacVolume() async -> (percent: Int, muted: Bool)? {
        guard let out = try? await runAppleScript("get volume settings") else { return nil }
        // Format: "output volume:56, input volume:50, alert volume:100, output muted:false"
        var pct = 50
        var muted = false
        for part in out.split(separator: ",") {
            let kv = part.split(separator: ":", maxSplits: 1)
            guard kv.count == 2 else { continue }
            let k = kv[0].trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            let v = kv[1].trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
            if k == "output volume", let n = Int(v) { pct = max(0, min(100, n)) }
            if k == "output muted" { muted = (v == "true") }
        }
        return (pct, muted)
    }

    private func runAppleScript(_ script: String) async throws -> String {
        try await run("/usr/bin/osascript", ["-e", script], timeout: Self.readTimeout)
    }
}

/// Watches the frontmost macOS application via `NSWorkspace` notifications and notifies `ActionEngine` for
/// per-app automatic page switching (D-050).
@MainActor
final class ActiveAppWatcher {
    private let onActivate: @MainActor (String?, String?) -> Void
    private var token: (any NSObjectProtocol)?

    init(onActivate: @escaping @MainActor (String?, String?) -> Void) {
        self.onActivate = onActivate
    }

    func start() {
        guard token == nil else { return }
        token = NSWorkspace.shared.notificationCenter.addObserver(
            forName: NSWorkspace.didActivateApplicationNotification,
            object: nil,
            queue: .main
        ) { [weak self] notification in
            let app = notification.userInfo?[NSWorkspace.applicationUserInfoKey] as? NSRunningApplication
            let bundleId = app?.bundleIdentifier
            let name = app?.localizedName
            MainActor.assumeIsolated {
                self?.onActivate(bundleId, name)
            }
        }
    }

    func stop() {
        if let token {
            NSWorkspace.shared.notificationCenter.removeObserver(token)
            self.token = nil
        }
    }
}

/// Enumerates installed and running macOS applications for the editor's app picker.
@MainActor
enum InstalledApps {
    static func list() -> [InstalledAppInfo] {
        let fm = FileManager.default
        var byKey: [String: InstalledAppInfo] = [:]

        let dirs = [
            URL(filePath: "/Applications", directoryHint: .isDirectory),
            URL(filePath: "/System/Applications", directoryHint: .isDirectory),
            URL(filePath: "/System/Applications/Utilities", directoryHint: .isDirectory),
            fm.homeDirectoryForCurrentUser.appending(path: "Applications", directoryHint: .isDirectory),
        ]

        for dir in dirs {
            guard let items = try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil) else { continue }
            for url in items where url.pathExtension.lowercased() == "app" {
                let bundle = Bundle(url: url)
                let bundleId = bundle?.bundleIdentifier ?? ""
                let name = (bundle?.object(forInfoDictionaryKey: "CFBundleDisplayName") as? String)
                    ?? (bundle?.object(forInfoDictionaryKey: "CFBundleName") as? String)
                    ?? url.deletingPathExtension().lastPathComponent
                let key = bundleId.isEmpty ? name.lowercased() : bundleId.lowercased()
                if byKey[key] == nil {
                    byKey[key] = InstalledAppInfo(name: name, bundleId: bundleId, path: url.path)
                }
            }
        }

        for app in NSWorkspace.shared.runningApplications where app.activationPolicy == .regular {
            guard let name = app.localizedName, !name.isEmpty else { continue }
            let bundleId = app.bundleIdentifier ?? ""
            let path = app.bundleURL?.path ?? ""
            let key = bundleId.isEmpty ? name.lowercased() : bundleId.lowercased()
            if byKey[key] == nil {
                byKey[key] = InstalledAppInfo(name: name, bundleId: bundleId, path: path)
            }
        }

        return byKey.values.sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
    }
}
