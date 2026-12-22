import Foundation
import os

/// Runs the shared `plugin-host` (Node.js) as a child process: starts it, logs what it prints, notices when it ends and
/// starts it again a few times.
@MainActor
public final class PluginHostProcess {
    /// Why no plugins are running, for the editor (`plugins.list`).
    public enum Problem: String, Sendable {
        case nodeMissing = "node_missing"
        case hostMissing = "host_missing"
        case crashed
    }

    public struct Configuration: Sendable {
        public var node: URL?
        public var script: URL?
        /// Added to the app's own environment.
        public var environment: [String: String]
        /// Pauses before each new start after the host ended by itself; after the last one it stays off.
        public var restartDelays: [Duration]
        /// A host that ran this long gets all its restarts back.
        public var stableAfter: Duration

        public init(node: URL? = PluginHostProcess.findNode(), script: URL? = PluginHostProcess.findScript(),
                    environment: [String: String] = [:],
                    restartDelays: [Duration] = [.seconds(1), .seconds(5), .seconds(30)], stableAfter: Duration = .seconds(60)) {
            self.node = node
            self.script = script
            self.environment = environment
            self.restartDelays = restartDelays
            self.stableAfter = stableAfter
        }
    }

    public private(set) var problem: Problem?
    /// The last lines the host printed.
    public private(set) var recentOutput: [String] = []
    /// How often the host was started, and the process id of the running one.
    public private(set) var starts = 0
    public var processIdentifier: Int32? { process?.processIdentifier }

    private let configuration: Configuration
    private var process: Process?
    /// The host ends when this closes, which the system does however the app ends.
    private var lifeline: Pipe?
    private var startedAt = ContinuousClock.now
    private var restarts = 0
    private var restart: Task<Void, Never>?

    private static let log = Logger(subsystem: "org.deckpult.app", category: "plugins")

    public init(configuration: Configuration = Configuration()) {
        self.configuration = configuration
    }

    public func start(port: UInt16, token: String) {
        guard process == nil, port > 0 else { return }
        restart?.cancel()
        restart = nil
        guard let script = configuration.script else { return fail(.hostMissing, "plugin-host is not built") }
        guard let node = configuration.node else { return fail(.nodeMissing, "Node.js not found") }

        let child = Process()
        child.executableURL = node
        child.arguments = [script.path]
        var environment = ProcessInfo.processInfo.environment.merging(configuration.environment) { $1 }
        environment["DECKPULT_PLUGIN_PORT"] = String(port)
        environment["DECKPULT_PLUGIN_TOKEN"] = token
        environment["DECKPULT_PLUGIN_LIFELINE"] = "stdin"
        child.environment = environment
        let lifeline = Pipe()
        let output = Pipe()
        child.standardInput = lifeline
        child.standardOutput = output
        child.standardError = output
        let lines = LineBuffer()
        output.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let data = handle.availableData
            if data.isEmpty { handle.readabilityHandler = nil }
            let complete = lines.add(data)
            guard !complete.isEmpty else { return }
            Task { @MainActor in self?.printed(complete) }
        }
        child.terminationHandler = { [weak self] ended in
            let status = ended.terminationStatus
            let signal = ended.terminationReason == .uncaughtSignal
            let pid = ended.processIdentifier
            Task { @MainActor in
                self?.ended(pid: pid, reason: signal ? "signal \(status)" : "exit code \(status)", port: port, token: token)
            }
        }
        do {
            try child.run()
        } catch {
            output.fileHandleForReading.readabilityHandler = nil
            return fail(.crashed, "cannot start: \(error.localizedDescription)")
        }
        process = child
        self.lifeline = lifeline
        startedAt = .now
        starts += 1
        problem = nil
        Self.log.info("plugin-host started (pid \(child.processIdentifier, privacy: .public))")
    }

    public func stop() {
        restart?.cancel()
        restart = nil
        let child = process
        process = nil
        if let child, child.isRunning { child.terminate() }
        try? lifeline?.fileHandleForWriting.close()
        lifeline = nil
    }

    private func fail(_ problem: Problem, _ detail: String) {
        self.problem = problem
        Self.log.error("no plugins: \(detail, privacy: .public)")
    }

    private func printed(_ lines: [String]) {
        for line in lines { Self.log.notice("plugin-host: \(line, privacy: .public)") }
        recentOutput = Array((recentOutput + lines).suffix(50))
    }

    private func ended(pid: Int32, reason: String, port: UInt16, token: String) {
        // After `stop` there is no process, or already the next one.
        guard let process, process.processIdentifier == pid else { return }
        self.process = nil
        lifeline = nil
        if ContinuousClock.now - startedAt >= configuration.stableAfter { restarts = 0 }
        guard restarts < configuration.restartDelays.count else {
            return fail(.crashed, "plugin-host ended (\(reason)), no further restart")
        }
        let delay = configuration.restartDelays[restarts]
        restarts += 1
        fail(.crashed, "plugin-host ended (\(reason)), restart in \(delay)")
        restart = Task { [weak self] in
            try? await Task.sleep(for: delay)
            guard !Task.isCancelled else { return }
            self?.start(port: port, token: token)
        }
    }

    // MARK: - Finding Node and the host

    /// The app bundle this code runs in; nil for `swift run` and tests.
    public nonisolated static var appBundle: URL? {
        Bundle.main.bundleURL.pathExtension == "app" ? Bundle.main.bundleURL : nil
    }

    /// The app brings its own Node (scripts/release-mac.sh) and uses no other: what is installed may be missing, too old,
    /// or changed by any program. Only a development build takes the installed one.
    public nonisolated static func findNode(app: URL? = appBundle) -> URL? {
        let paths = app.map { [$0.appending(path: "Contents/Helpers/node").path] }
            ?? ["/opt/homebrew/bin/node", "/usr/local/bin/node", "/usr/bin/node"]
        return paths.first { FileManager.default.isExecutableFile(atPath: $0) }.map { URL(filePath: $0) }
    }

    /// In the app's resources; for a development build `plugin-host/dist` above the executable
    /// (`app-macos/.build/…/DeckPult`), else in the working folder.
    public nonisolated static func findScript(app: URL? = appBundle) -> URL? {
        let relative = "plugin-host/dist/plugin-host/src/index.js"
        var candidates: [URL] = []
        if let app {
            candidates.append(app.appending(path: "Contents/Resources").appending(path: relative))
        } else {
            var folder = URL(filePath: CommandLine.arguments[0]).deletingLastPathComponent()
            for _ in 0..<6 {
                candidates.append(folder.appending(path: relative))
                folder = folder.deletingLastPathComponent()
            }
            candidates.append(URL(filePath: FileManager.default.currentDirectoryPath).appending(path: relative))
        }
        return candidates.first { FileManager.default.fileExists(atPath: $0.path) }
    }
}

/// Cuts a byte stream into lines. Lines are limited, so a host that never ends one cannot fill the memory.
private final class LineBuffer: Sendable {
    private static let maxLine = 1000
    private let rest = OSAllocatedUnfairLock(initialState: Data())

    /// The lines that `data` completes; empty data (end of the stream) completes the last one.
    func add(_ data: Data) -> [String] {
        rest.withLock { rest in
            rest.append(data)
            var parts = rest.split(separator: UInt8(ascii: "\n"), omittingEmptySubsequences: false).map { Data($0) }
            let last = parts.removeLast()
            if data.isEmpty || last.count > Self.maxLine {
                parts.append(last)
                rest = Data()
            } else {
                rest = last
            }
            return parts.filter { !$0.isEmpty }.map { String(decoding: $0.prefix(Self.maxLine), as: UTF8.self) }
        }
    }
}
