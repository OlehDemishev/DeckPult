import DeckPultLayouts
import Foundation
import Testing
import os

/// Programs started by the app: widget commands (`ProcessRunner`), the plugin host (`PluginHostProcess`) and the lock
/// that keeps a second copy of the app away.
@Suite(.timeLimit(.minutes(1))) struct ProcessTests {
    private func zsh(_ command: String, capture: Bool = true, timeout: Duration? = .seconds(10)) async throws -> ProcessRunner.Output {
        try await ProcessRunner.run(URL(filePath: "/bin/zsh"), ["-c", command], capture: capture, timeout: timeout)
    }

    private func isRunning(_ pid: Int32) -> Bool { kill(pid, 0) == 0 }

    @Test func outputLargerThanAPipeDoesNotHang() async throws {
        let output = try await zsh("print first; head -c 1000000 /dev/zero | tr '\\0' 'x'; exit 3")
        #expect(output.status == 3)
        #expect(output.text.hasPrefix("first\nxxx"))
        #expect(output.data.count == 64 * 1024)
        #expect(try await zsh("head -c 1000000 /dev/zero", capture: false).data.isEmpty)
    }

    @Test(arguments: ["sleep 60", "yes", "yes > /dev/null | cat"])
    func aCommandThatNeverEndsTimesOut(_ command: String) async throws {
        let start = ContinuousClock.now
        await #expect(throws: ProcessRunner.Failure.timedOut) { try await zsh(command, timeout: .milliseconds(400)) }
        #expect(ContinuousClock.now - start < .seconds(30))
    }

    @Test func aTimeoutEndsWhatTheCommandStarted() async throws {
        let folder = scratchFolder()
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: folder) }
        let file = folder.appending(path: "pid")
        _ = try? await zsh("sleep 60 & print $! > '\(file.path)'; wait", timeout: .milliseconds(600))
        let pid = try #require(Int32(String(contentsOf: file, encoding: .utf8).trimmingCharacters(in: .whitespacesAndNewlines)))
        #expect(await eventually { !self.isRunning(pid) })
    }

    @Test func aBackgroundChildDoesNotKeepTheResultBack() async throws {
        let start = ContinuousClock.now
        let output = try await zsh("sleep 8 & print ready")
        #expect(output.text == "ready\n")
        #expect(ContinuousClock.now - start < .seconds(4))
    }

    @Test func aProgramThatCannotStartThrows() async {
        await #expect(throws: ProcessRunner.Failure.self) {
            try await ProcessRunner.run(URL(filePath: "/nonexistent"), [], timeout: nil)
        }
    }

    // MARK: - Plugin host process

    /// A stand-in for `node`: a shell script that gets the "plugin host" as its argument.
    @MainActor
    private func host(_ script: String, delays: [Duration] = []) throws -> (PluginHostProcess, URL) {
        let folder = scratchFolder()
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let file = folder.appending(path: "host.sh")
        try Data(script.utf8).write(to: file)
        return (PluginHostProcess(configuration: .init(node: URL(filePath: "/bin/sh"), script: file, restartDelays: delays)), folder)
    }

    @Test @MainActor func anEarlyExitIsReportedWithItsOutputAndRestarted() async throws {
        let (process, folder) = try host("echo on-out; echo 'SyntaxError: no export' >&2; printf unfinished; exit 7",
                                         delays: [.milliseconds(20), .milliseconds(20)])
        defer { try? FileManager.default.removeItem(at: folder) }
        process.start(port: 1, token: "t")
        #expect(process.problem == nil)
        #expect(await eventually { process.starts == 3 && process.problem == .crashed && process.processIdentifier == nil })
        #expect(await eventually { process.recentOutput.filter { $0 == "SyntaxError: no export" }.count == 3 })
        #expect(process.recentOutput.contains("on-out") && process.recentOutput.contains("unfinished"))
        try await Task.sleep(for: .milliseconds(100))
        #expect(process.starts == 3, "it stays off after the last restart")
    }

    @Test @MainActor func theHostGetsPortTokenAndALifelineAndStops() async throws {
        let (process, folder) = try host("""
            echo "$DECKPULT_PLUGIN_PORT $DECKPULT_PLUGIN_TOKEN $DECKPULT_PLUGIN_LIFELINE"
            trap '' TERM
            cat > /dev/null
            """, delays: [.milliseconds(10)])
        defer { try? FileManager.default.removeItem(at: folder) }
        process.start(port: 4711, token: "secret")
        #expect(await eventually { process.recentOutput == ["4711 secret stdin"] })
        let pid = try #require(process.processIdentifier)
        // This host ignores SIGTERM and ends only because its stdin closes, as after a crash of the app.
        process.stop()
        #expect(await eventually { !self.isRunning(pid) })
        try await Task.sleep(for: .milliseconds(100))
        #expect(process.starts == 1 && process.problem == nil, "stopping is no crash")
    }

    @Test @MainActor func aMissingNodeOrHostIsNamed() {
        let noNode = PluginHostProcess(configuration: .init(node: nil, script: URL(filePath: "/x")))
        noNode.start(port: 1, token: "t")
        #expect(noNode.problem == .nodeMissing)
        let noHost = PluginHostProcess(configuration: .init(node: URL(filePath: "/bin/sh"), script: nil))
        noHost.start(port: 1, token: "t")
        #expect(noHost.problem == .hostMissing)
    }

    // MARK: - One copy of the app

    @Test func anAppUsesOnlyTheNodeAndHostInItsOwnBundle() throws {
        let app = FileManager.default.temporaryDirectory.appending(path: "deckpult-\(UUID().uuidString)/DeckPult.app")
        defer { try? FileManager.default.removeItem(at: app.deletingLastPathComponent()) }
        // Not the installed Node and not a host in some folder above, whatever this computer has.
        #expect(PluginHostProcess.findNode(app: app) == nil)
        #expect(PluginHostProcess.findScript(app: app) == nil)

        let node = app.appending(path: "Contents/Helpers/node")
        let script = app.appending(path: "Contents/Resources/plugin-host/dist/plugin-host/src/index.js")
        for file in [node, script] {
            try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
            try Data().write(to: file)
        }
        #expect(PluginHostProcess.findNode(app: app) == nil) // not executable
        try FileManager.default.setAttributes([.posixPermissions: 0o755], ofItemAtPath: node.path)
        #expect(PluginHostProcess.findNode(app: app)?.path == node.path)
        #expect(PluginHostProcess.findScript(app: app)?.path == script.path)
    }

    @Test func onlyOneCopyHoldsTheLock() async throws {
        let folder = scratchFolder()
        defer { try? FileManager.default.removeItem(at: folder) }
        var first: InstanceLock?
        if case .acquired(let lock) = InstanceLock.acquire(in: folder) { first = lock }
        #expect(first != nil)
        guard case .heldByOther = InstanceLock.acquire(in: folder) else { Issue.record("a second copy got in"); return }
        first = nil
        // Not at once: a program that another test is just starting holds a copy of every descriptor until its exec.
        #expect(await eventually { if case .acquired = InstanceLock.acquire(in: folder) { true } else { false } })
    }
}
