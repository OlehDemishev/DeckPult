import AppKit
import Darwin
import DeckPultLayouts
import Foundation
import os

/// Executes host-side actions on macOS using AppKit (`NSWorkspace`) and `Process`.
struct MacOSActionExecutor: HostActionExecutor {
    private static let log = Logger(subsystem: "org.deckpult.app", category: "actions")

    func openApp(_ app: String) async throws {
        let query = app.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !query.isEmpty else {
            throw HostActionError.executionFailed("empty application name")
        }
        try await MainActor.run {
            let workspace = NSWorkspace.shared
            // 1. If already running (matching bundle ID or localized name), activate it immediately.
            let lower = query.lowercased()
            if let running = workspace.runningApplications.first(where: {
                $0.bundleIdentifier?.lowercased() == lower || $0.localizedName?.lowercased() == lower
            }) {
                running.activate(options: [.activateAllWindows])
                if let url = running.bundleURL {
                    let cfg = NSWorkspace.OpenConfiguration()
                    cfg.activates = true
                    workspace.openApplication(at: url, configuration: cfg, completionHandler: nil)
                }
                return
            }

            // 2. Resolve application URL by path, bundle ID, or standard Applications folders.
            guard let url = Self.resolveAppURL(query) else {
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

    func openURL(_ url: URL) async throws {
        let opened = await MainActor.run {
            NSWorkspace.shared.open(url)
        }
        if !opened {
            throw HostActionError.executionFailed("cannot open URL")
        }
    }

    func runShell(_ command: String, workingDir: String?) async throws {
        _ = try await runShellOutput(command, workingDir: workingDir)
    }

    func runShellOutput(_ command: String, workingDir: String?) async throws -> String {
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<String, any Error>) in
            let process = Process()
            let pipe = Pipe()
            process.executableURL = URL(filePath: "/bin/zsh")
            process.arguments = ["-lc", command]
            if let workingDir, !workingDir.isEmpty {
                let expanded = (workingDir as NSString).expandingTildeInPath
                process.currentDirectoryURL = URL(filePath: expanded, directoryHint: .isDirectory)
            }
            process.standardInput = FileHandle.nullDevice
            process.standardOutput = pipe
            process.standardError = FileHandle.nullDevice
            process.terminationHandler = { proc in
                let data = pipe.fileHandleForReading.readDataToEndOfFile()
                if proc.terminationStatus == 0 {
                    continuation.resume(returning: String(decoding: data, as: UTF8.self))
                } else {
                    continuation.resume(throwing: HostActionError.executionFailed("exit code \(proc.terminationStatus)"))
                }
            }
            do {
                try process.run()
            } catch {
                continuation.resume(throwing: HostActionError.executionFailed(error.localizedDescription))
            }
        }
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
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<String, any Error>) in
            let process = Process()
            let pipe = Pipe()
            process.executableURL = URL(filePath: "/usr/bin/osascript")
            process.arguments = ["-e", script]
            process.standardInput = FileHandle.nullDevice
            process.standardOutput = pipe
            process.standardError = FileHandle.nullDevice
            process.terminationHandler = { proc in
                let data = pipe.fileHandleForReading.readDataToEndOfFile()
                if proc.terminationStatus == 0 {
                    continuation.resume(returning: String(decoding: data, as: UTF8.self))
                } else {
                    continuation.resume(throwing: HostActionError.executionFailed("osascript exit \(proc.terminationStatus)"))
                }
            }
            do {
                try process.run()
            } catch {
                continuation.resume(throwing: HostActionError.executionFailed(error.localizedDescription))
            }
        }
    }

    private static func resolveAppURL(_ query: String) -> URL? {
        let fm = FileManager.default
        if query.hasPrefix("/") || query.hasPrefix("~") {
            let expanded = (query as NSString).expandingTildeInPath
            if fm.fileExists(atPath: expanded) {
                return URL(filePath: expanded)
            }
        }
        if let byBundle = NSWorkspace.shared.urlForApplication(withBundleIdentifier: query) {
            return byBundle
        }
        let targetName = query.lowercased().hasSuffix(".app") ? query.lowercased() : "\(query.lowercased()).app"
        let dirs = [
            URL(filePath: "/Applications", directoryHint: .isDirectory),
            URL(filePath: "/System/Applications", directoryHint: .isDirectory),
            URL(filePath: "/System/Applications/Utilities", directoryHint: .isDirectory),
            fm.homeDirectoryForCurrentUser.appending(path: "Applications", directoryHint: .isDirectory),
        ]
        for dir in dirs {
            let direct = dir.appending(path: query.hasSuffix(".app") ? query : "\(query).app")
            if fm.fileExists(atPath: direct.path) { return direct }
            if let items = try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil) {
                if let match = items.first(where: { $0.lastPathComponent.lowercased() == targetName }) {
                    return match
                }
            }
        }
        return nil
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

/// Launches the shared `plugin-host` Node.js child process pointed at the app's loopback WebSocket `PluginHub`.
@MainActor
final class PluginProcessLauncher {
    private var process: Process?
    private static let log = Logger(subsystem: "org.deckpult.app", category: "plugins")

    func start(port: UInt16, token: String) {
        guard process == nil, port > 0 else { return }
        guard let script = Self.findPluginHostEntry(), let node = Self.findNodeBinary() else {
            Self.log.info("plugin-host not launched: node or dist/index.js not found")
            return
        }
        let proc = Process()
        proc.executableURL = node
        proc.arguments = [script.path]
        var env = ProcessInfo.processInfo.environment
        env["DECKPULT_PLUGIN_PORT"] = String(port)
        env["DECKPULT_PLUGIN_TOKEN"] = token
        proc.environment = env
        proc.standardInput = FileHandle.nullDevice
        proc.standardOutput = FileHandle.nullDevice
        proc.standardError = FileHandle.nullDevice
        do {
            try proc.run()
            process = proc
            Self.log.info("plugin-host started (pid \(proc.processIdentifier, privacy: .public)) on port \(port, privacy: .public)")
        } catch {
            Self.log.error("failed to launch plugin-host: \(error.localizedDescription, privacy: .public)")
        }
    }

    func stop() {
        if let proc = process, proc.isRunning {
            proc.terminate()
        }
        process = nil
    }

    private static func findNodeBinary() -> URL? {
        let candidates = ["/opt/homebrew/bin/node", "/usr/local/bin/node", "/usr/bin/node"]
        let fm = FileManager.default
        for p in candidates where fm.isExecutableFile(atPath: p) {
            return URL(filePath: p)
        }
        return nil
    }

    private static func findPluginHostEntry() -> URL? {
        let fm = FileManager.default
        let rel = "plugin-host/dist/plugin-host/src/index.js"
        // 1. Check relative to executable path (e.g. app-macos/.build/debug/DeckPult -> repo root)
        var dir = URL(filePath: CommandLine.arguments[0]).deletingLastPathComponent()
        for _ in 0..<6 {
            let candidate = dir.appending(path: rel)
            if fm.fileExists(atPath: candidate.path) { return candidate }
            dir = dir.deletingLastPathComponent()
        }
        // 2. Check current working directory
        let cwdCandidate = URL(filePath: fm.currentDirectoryPath).appending(path: rel)
        if fm.fileExists(atPath: cwdCandidate.path) { return cwdCandidate }
        return nil
    }
}
