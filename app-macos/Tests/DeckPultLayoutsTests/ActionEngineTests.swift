import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import Foundation
import os
import SwiftProtobuf
import Testing

private final class RecordingExecutor: HostActionExecutor, @unchecked Sendable {
    let calls = OSAllocatedUnfairLock(initialState: [String]())

    func openApp(_ app: String) async throws {
        calls.withLock { $0.append("app:\(app)") }
    }

    func openURL(_ url: URL) async throws {
        calls.withLock { $0.append("url:\(url.absoluteString)") }
    }

    func runShell(_ command: String, workingDir: String?) async throws {
        let wd = workingDir ?? ""
        calls.withLock { $0.append("shell:\(command)|\(wd)") }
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
}
