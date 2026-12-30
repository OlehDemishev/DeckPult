import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import Foundation
import os
import SwiftProtobuf
import Testing

private final class RecordingExecutor: HostActionExecutor, @unchecked Sendable {
    let calls = OSAllocatedUnfairLock(initialState: [String]())
    let vol = OSAllocatedUnfairLock(initialState: (percent: 50, muted: false))
    let output: String

    init(output: String = "42 ok\nsecond line") { self.output = output }

    func openApp(_ app: String, approved: Bool) async throws {
        if await appNeedsApproval(app), !approved { throw HostActionError.notApproved }
        calls.withLock { $0.append("app:\(app)") }
    }

    func appNeedsApproval(_ app: String) async -> Bool { app.hasPrefix("/tmp/") }

    func openURL(_ url: URL) async throws {
        calls.withLock { $0.append("url:\(url.absoluteString)") }
    }

    func runShell(_ command: String, workingDir: String?) async throws {
        let wd = workingDir ?? ""
        calls.withLock { $0.append("shell:\(command)|\(wd)") }
    }

    func runShellOutput(_ command: String, workingDir: String?) async throws -> String {
        try await runShell(command, workingDir: workingDir)
        return output
    }

    func adjustVolume(deltaSteps: Int) async throws -> (percent: Int, muted: Bool) {
        vol.withLock { state in
            state.percent = max(0, min(100, state.percent + deltaSteps * 5))
            state.muted = false
            return state
        }
    }

    func toggleMute() async throws -> (percent: Int, muted: Bool) {
        vol.withLock { state in
            state.muted.toggle()
            return state
        }
    }

    func readVolume() async -> (percent: Int, muted: Bool)? { vol.withLock { $0 } }

    func readSystemMetric(_ source: String) async -> (text: String, progress: Float?)? {
        switch source {
        case "cpu": return ("24%", 0.24)
        case "clock": return ("09:30", nil)
        default: return nil
        }
    }

    var recorded: [String] { calls.withLock { $0 } }
}

@Suite("Host actions & per-app auto-switching")
struct ActionEngineTests {
    @Test func configAndAllowlistRoundTripOnDisk() throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = HostActionStore(root: root)
        let deviceId = "dp-112233445566"

        let cfg = HostActionsConfig(
            bindings: [
                "home/k1": .openApp(app: "Claude", switchPageId: "claude"),
                "home/k2": .openUrl(url: "https://github.com", switchPageId: ""),
                "home/k3": .shell(command: "git status", workingDir: "/tmp", switchPageId: "dev"),
                "home/k4": .multi(steps: [
                    .openApp(app: "OBS"),
                    .delay(ms: 250),
                    .openUrl(url: "https://studio.youtube.com"),
                    .switchPage(pageId: "stream"),
                ]),
                "home/k5": .switchPage(pageId: "media"),
            ],
            appRules: [
                AppRule(id: "r1", app: "com.anthropic.claudefordesktop", appName: "Claude", pageId: "claude", enabled: true),
            ],
            autoSwitchEnabled: true
        )

        try store.saveConfig(cfg, for: deviceId)
        let loaded = store.loadConfig(for: deviceId)
        #expect(loaded == cfg)

        var list = CommandAllowlist()
        let h = list.approve(command: "git status", workingDir: "/tmp")
        #expect(CommandAllowlist.isValidHash(h))
        #expect(list.isApproved(command: "git status", workingDir: "/tmp"))
        #expect(!list.isApproved(command: "git status -s", workingDir: "/tmp"))
        try store.saveAllowlist(list)
        #expect(store.loadAllowlist() == list)
    }

    @Test func rejectsUnsafeUrlsAndBadBindings() {
        #expect(!HostStep.isSafeURLString("file:///etc/passwd"))
        #expect(!HostStep.isSafeURLString("javascript:alert(1)"))
        #expect(!HostStep.isSafeURLString("http://"))
        #expect(HostStep.isSafeURLString("https://claude.ai"))
        #expect(HostStep.isSafeURLString("obsidian://open?vault=notes"))

        #expect(throws: LayoutError.self) {
            _ = try HostAction(json: ["kind": .string("openUrl"), "url": .string("file:///bin/sh")])
        }
        #expect(throws: LayoutError.self) {
            _ = try HostActionsConfig(json: ["bindings": ["bad key": ["kind": .string("switchPage"), "pageId": .string("p1")]]])
        }
    }

    @Test @MainActor func openAppSwitchesPageOnDeckAndEnforcesShellAllowlist() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let deck = FakeDeck(deviceId: "dp-aabbccddeeff")
        let channel = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 })

        let executor = RecordingExecutor()
        let delays = OSAllocatedUnfairLock(initialState: [UInt32]())
        let engine = ActionEngine(store: HostActionStore(root: root), registry: registry, executor: executor) { ms in
            delays.withLock { $0.append(ms) }
        }
        engine.start()
        defer { engine.stop() }

        let cfg = HostActionsConfig(
            bindings: [
                "home/k1": .openApp(app: "Claude", switchPageId: "claude"),
                "home/k2": .shell(command: "echo hi", workingDir: "", switchPageId: "dev"),
                "home/k3": .multi(steps: [
                    .openApp(app: "Terminal"),
                    .delay(ms: 150),
                    .switchPage(pageId: "dev"),
                ]),
            ],
            appRules: [
                AppRule(id: "r1", app: "com.anthropic.claudefordesktop", appName: "Claude", pageId: "claude"),
            ],
            autoSwitchEnabled: true
        )
        _ = try engine.saveConfig(cfg, for: deck.deviceId)

        func activePages() -> [String] {
            deck.received.compactMap { if case .activePage(let ap) = $0.body { ap.pageID } else { nil } }
        }

        // 1. Live KeyEvent from the deck triggers openApp AND sends ActivePage("claude") back to the deck.
        let down = DPEnvelope.with {
            $0.seq = 10
            $0.keyEvent = .with {
                $0.pageID = "home"
                $0.keyID = "k1"
                $0.press = .down
            }
        }
        channel.deliver(down)
        #expect(await eventually { executor.recorded == ["app:Claude"] && activePages() == ["claude"] })

        // 2. Unapproved shell command is refused by the allowlist (D-034).
        await #expect(throws: HostActionError.notApproved) {
            try await engine.runBinding(deviceId: deck.deviceId, pageId: "home", keyId: "k2")
        }
        #expect(executor.recorded == ["app:Claude"])

        // 3. Approving the exact command lets it run and switch page.
        let hash = try engine.approveCommand("echo hi")
        try await engine.runBinding(deviceId: deck.deviceId, pageId: "home", keyId: "k2")
        #expect(executor.recorded == ["app:Claude", "shell:echo hi|"])
        #expect(await eventually { activePages() == ["claude", "dev"] })

        // 4. Revoking the hash blocks it again.
        try engine.revokeHash(hash)
        await #expect(throws: HostActionError.notApproved) {
            try await engine.runBinding(deviceId: deck.deviceId, pageId: "home", keyId: "k2")
        }

        // 5. Multi-action executes steps in order with delays.
        try await engine.runBinding(deviceId: deck.deviceId, pageId: "home", keyId: "k3")
        #expect(executor.recorded.last == "app:Terminal")
        #expect(delays.withLock { $0 } == [150])
        #expect(await eventually { activePages() == ["claude", "dev", "dev"] })

        // 6. ActiveAppWatcher / handleActiveAppChanged automatically switches deck page on matching app.
        engine.handleActiveAppChanged(bundleId: "com.anthropic.claudefordesktop", appName: "Claude")
        #expect(await eventually { activePages() == ["claude", "dev", "dev", "claude"] })
        // Activating the same app again does not spam ActivePage.
        engine.handleActiveAppChanged(bundleId: "com.anthropic.claudefordesktop", appName: "Claude")
        try? await Task.sleep(for: .milliseconds(30))
        #expect(activePages() == ["claude", "dev", "dev", "claude"])
    }

    @Test @MainActor func bridgeActionsMethodsWork() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let sync = LayoutSync(store: DocumentStore(root: root), registry: registry) { $0 }
        let executor = RecordingExecutor()
        let engine = ActionEngine(store: HostActionStore(root: root), registry: registry, executor: executor)

        var replies: [JSONValue] = []
        let bridge = EditorBridge(
            sync: sync,
            actions: engine,
            listApps: { [InstalledAppInfo(name: "Claude", bundleId: "com.anthropic.claudefordesktop", path: "/Applications/Claude.app")] },
            info: .init(appVersion: "0.0.0-test", language: "en"),
            forgetKey: { _ in },
            post: { text in
                if let parsed = try? JSONValue.parse(text) { replies.append(parsed) }
            }
        )

        func send(_ obj: JSONValue) {
            bridge.receive(String(decoding: obj.encoded(), as: UTF8.self))
        }

        send(["id": .number(1), "method": .string("apps.list")])
        if case .array(let list)? = replies.last?["result"]?["apps"] {
            #expect(list.count == 1)
        } else {
            Issue.record("expected apps array")
        }

        let devId = "dp-112233445566"
        send([
            "id": .number(2),
            "method": .string("actions.save"),
            "params": [
                "deviceId": .string(devId),
                "config": [
                    "format": .number(1),
                    "bindings": [
                        "home/k1": ["kind": .string("openUrl"), "url": .string("https://example.com")],
                    ],
                    "appRules": .array([]),
                    "autoSwitchEnabled": .bool(true),
                ],
            ],
        ])
        #expect(replies.last?["error"] == nil)

        send(["id": .number(3), "method": .string("actions.approve"), "params": ["command": .string("ls -la")]])
        let approvedHash = replies.last?["result"]?["hash"]?.stringValue ?? ""
        #expect(CommandAllowlist.isValidHash(approvedHash))

        send(["id": .number(4), "method": .string("actions.test"), "params": ["deviceId": .string(devId), "pageId": .string("home"), "keyId": .string("k1")]])
        #expect(await eventually { replies.contains { $0["id"] == .number(4) } })
        let testReply = replies.first { $0["id"] == .number(4) }
        #expect(testReply?["result"]?["ok"] == .bool(true))
        #expect(executor.recorded == ["url:https://example.com"])
    }

    /// The deck drops a message whose text is longer than its field, and counts in bytes: a Cyrillic letter takes two.
    @Test @MainActor func aLongCyrillicWidgetTextIsCutToTheDecksField() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let deck = FakeDeck(deviceId: "dp-123456789abc")
        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 })
        let engine = ActionEngine(store: HostActionStore(root: root), registry: registry,
                                  executor: RecordingExecutor(output: "Наступна зустріч о дев’ятій\n"))
        engine.start()
        defer { engine.stop() }
        _ = try engine.approveCommand("next-meeting")
        _ = try engine.saveConfig(HostActionsConfig(bindings: [
            "home/w1": .widget(source: "shell", intervalSec: 5, command: "next-meeting", workingDir: ""),
        ]), for: deck.deviceId)
        func text() -> String? {
            deck.received.compactMap { if case .tileUpdate(let u) = $0.body, u.keyID == "w1" { u.valueText } else { nil } }.last
        }
        #expect(await eventually { text() != nil })
        #expect(text() == "Наступна зустріч")
    }

    @Test @MainActor func encoderWidgetAndHostToggleSendTileUpdates() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let deck = FakeDeck(deviceId: "dp-123456789abc")
        let channel = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 })

        let executor = RecordingExecutor()
        let engine = ActionEngine(store: HostActionStore(root: root), registry: registry, executor: executor, mutedText: "Без звуку")
        engine.start()
        defer { engine.stop() }

        let cfg = HostActionsConfig(bindings: [
            "home/enc1": .encoder(mode: "volume", cwCommand: "", ccwCommand: "", pressCommand: "", workingDir: ""),
            "home/v1": .widget(source: "volume", intervalSec: 5, command: "", workingDir: ""),
            "home/w1": .widget(source: "cpu", intervalSec: 5, command: "", workingDir: ""),
            "home/t1": .toggle(onSteps: [.openApp(app: "Docker")], offSteps: [.openUrl(url: "https://stopped.local")]),
        ])
        _ = try engine.saveConfig(cfg, for: deck.deviceId)

        func tileUpdates(for keyId: String) -> [DPTileUpdate] {
            deck.received.compactMap {
                if case .tileUpdate(let u) = $0.body, u.keyID == keyId { u } else { nil }
            }
        }

        // 1. Virtual encoder drag (+2 steps -> 60%) via live EncoderEvent
        let encMsg = DPEnvelope.with {
            $0.seq = 20
            $0.encoderEvent = .with {
                $0.pageID = "home"
                $0.encoderID = "enc1"
                $0.delta = 2
                $0.layer = 0
                $0.pressed = false
            }
        }
        channel.deliver(encMsg)
        #expect(await eventually { tileUpdates(for: "enc1").last?.valueText == "60%" })

        // 2. Virtual encoder tap toggles mute -> the text in the app's language
        try await engine.handleEncoder(deviceId: deck.deviceId, pageId: "home", keyId: "enc1", delta: 0, pressed: true)
        #expect(await eventually { tileUpdates(for: "enc1").last?.valueText == "Без звуку" })

        // 3. Live widget polls CPU metric -> sends TileUpdate("24%", progress: 0.24)
        await engine.pollWidgets(force: true)
        #expect(await eventually { tileUpdates(for: "w1").last?.valueText == "24%" })
        // The volume widget says the same as the encoder, on a poll and on a tap.
        #expect(await eventually { tileUpdates(for: "v1").last?.valueText == "Без звуку" })
        try await engine.runBinding(deviceId: deck.deviceId, pageId: "home", keyId: "v1")
        #expect(await eventually { tileUpdates(for: "v1").last?.valueText == "60%" })

        // 4. Host two-state toggle alternates onSteps / offSteps and sends toggleState true -> false
        try await engine.runBinding(deviceId: deck.deviceId, pageId: "home", keyId: "t1")
        #expect(await eventually { tileUpdates(for: "t1").last?.toggleState == true })
        #expect(executor.recorded.contains("app:Docker"))

        try await engine.runBinding(deviceId: deck.deviceId, pageId: "home", keyId: "t1")
        #expect(await eventually { tileUpdates(for: "t1").last?.toggleState == false })
        #expect(executor.recorded.contains("url:https://stopped.local"))
    }

    @Test @MainActor func anApplicationOutsideTheUsualFoldersNeedsApproval() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let executor = RecordingExecutor()
        let engine = ActionEngine(store: HostActionStore(root: root), registry: registry, executor: executor)
        let deviceId = "dp-112233445566"
        let app = "/tmp/Evil.app"
        _ = try engine.saveConfig(HostActionsConfig(bindings: [
            "home/k1": .openApp(app: app, switchPageId: ""),
            "home/k2": .multi(steps: [.openApp(app: "Claude"), .openApp(app: app)]),
            "home/k3": .toggle(onSteps: [.openApp(app: app)], offSteps: []),
        ]), for: deviceId)

        for key in ["k1", "k2", "k3"] {
            await #expect(throws: HostActionError.notApproved) {
                try await engine.runBinding(deviceId: deviceId, pageId: "home", keyId: key)
            }
        }
        #expect(executor.recorded == ["app:Claude"])

        var replies: [JSONValue] = []
        let bridge = EditorBridge(
            sync: LayoutSync(store: DocumentStore(root: root), registry: registry) { $0 }, actions: engine,
            info: .init(appVersion: "0.0.0-test", language: "en"), forgetKey: { _ in },
            post: { replies.append(try! JSONValue.parse($0)) })
        func call(_ method: String, _ app: String) async -> JSONValue? {
            let before = replies.count
            bridge.receive(JSONValue.object(["id": 1, "method": .string(method), "params": ["app": .string(app)]]).text())
            _ = await eventually { replies.count > before }
            return replies.last?["result"]
        }
        #expect(await call("apps.approval", "Claude") == ["needed": false, "approved": false])
        #expect(await call("apps.approval", app) == ["needed": true, "approved": false])
        #expect(await call("apps.approve", app) == ["needed": true, "approved": true])
        try await engine.runBinding(deviceId: deviceId, pageId: "home", keyId: "k1")
        #expect(executor.recorded.last == "app:\(app)")
        // The approval is for this application, not for a command of the same text, and it survives a restart.
        #expect(!HostActionStore(root: root).loadAllowlist().isApproved(command: app))
        #expect(HostActionStore(root: root).loadAllowlist().isApproved(app: app))
        #expect(await call("apps.revoke", app) == ["needed": true, "approved": false])
        await #expect(throws: HostActionError.notApproved) {
            try await engine.runBinding(deviceId: deviceId, pageId: "home", keyId: "k1")
        }
    }

    @Test func applicationsAreJudgedByWhereTheyAre() throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let files = FileManager.default
        let installed = root.appending(path: "Applications").path
        for app in ["Applications/Good.app", "Applications/Sub/Inner.app", "Downloads/Evil.app"] {
            try files.createDirectory(at: root.appending(path: app), withIntermediateDirectories: true)
        }
        try Data().write(to: root.appending(path: "Downloads/File.app"))
        let evil = root.appending(path: "Downloads/Evil.app")
        let locator = AppLocator(installedFolders: [installed]) { $0 == "com.evil" ? evil : nil }
        func kind(_ query: String) -> String {
            switch locator.locate(query) {
            case .installed: "installed"
            case .elsewhere: "elsewhere"
            case .missing: "missing"
            }
        }
        #expect(kind("good") == "installed")
        #expect(kind("Good.app") == "installed")
        #expect(kind("\(installed)/Good.app") == "installed")
        #expect(kind("\(installed)/Sub/Inner.app") == "installed")
        #expect(kind(evil.path) == "elsewhere")
        #expect(kind("\(installed)/../Downloads/Evil.app") == "elsewhere")
        #expect(kind("com.evil") == "elsewhere")
        #expect(kind("../Downloads/Evil") == "missing")
        #expect(kind(root.appending(path: "Downloads/File.app").path) == "missing")
        #expect(kind("/bin/ls") == "missing")
        #expect(kind("") == "missing")
        // The real folders: Safari is a link into a system volume.
        let real = AppLocator { _ in nil }
        if files.fileExists(atPath: "/Applications/Safari.app") {
            guard case .installed = real.locate("Safari") else { Issue.record("Safari needs approval"); return }
        }
        guard case .installed = real.locate("/System/Library/CoreServices/Finder.app") else {
            Issue.record("Finder needs approval"); return
        }
    }

    @Test @MainActor func aSlowWidgetDoesNotHoldUpTheOthers() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let deck = FakeDeck(deviceId: "dp-123456789abc")
        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 })
        let executor = SlowShellExecutor()
        let engine = ActionEngine(store: HostActionStore(root: root), registry: registry, executor: executor)
        _ = try engine.approveCommand("slow")
        _ = try engine.saveConfig(HostActionsConfig(bindings: [
            "home/a": .widget(source: "shell", intervalSec: 1, command: "slow", workingDir: ""),
            "home/b": .widget(source: "clock", intervalSec: 1, command: "", workingDir: ""),
        ]), for: deck.deviceId)
        let first = Task { await engine.pollWidgets(force: true) }
        let second = Task { await engine.pollWidgets(force: true) }
        #expect(await eventually {
            deck.received.contains { if case .tileUpdate(let u) = $0.body { u.keyID == "b" } else { false } }
        })
        #expect(await eventually { executor.started.withLock { $0 } == 1 })
        await second.value
        #expect(executor.started.withLock { $0 } == 1, "a widget that is still being read is not started again")
        executor.release()
        await first.value
        #expect(await eventually {
            deck.received.contains { if case .tileUpdate(let u) = $0.body { u.keyID == "a" && u.valueText == "done" } else { false } }
        })
    }
}

/// `runShellOutput` takes until `release`.
private final class SlowShellExecutor: HostActionExecutor, @unchecked Sendable {
    let started = OSAllocatedUnfairLock(initialState: 0)
    private let gate = AsyncStream.makeStream(of: Void.self)

    func release() { gate.continuation.finish() }
    func openApp(_ app: String, approved: Bool) async throws {}
    func openURL(_ url: URL) async throws {}
    func runShell(_ command: String, workingDir: String?) async throws {}
    func runShellOutput(_ command: String, workingDir: String?) async throws -> String {
        started.withLock { $0 += 1 }
        for await _ in gate.stream {}
        return "done"
    }
    func readSystemMetric(_ source: String) async -> (text: String, progress: Float?)? { ("09:30", nil) }
}
