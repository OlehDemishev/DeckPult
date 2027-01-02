import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import Foundation
import Testing

/// A plugin process' side of docs/PLUGINS.md over a real loopback WebSocket.
@MainActor
private final class PluginClient {
    private let task: URLSessionWebSocketTask
    private(set) var received: [JSONValue] = []
    private(set) var closed = false

    init(port: UInt16, origin: String? = nil) {
        var request = URLRequest(url: URL(string: "ws://127.0.0.1:\(port)/")!)
        if let origin { request.setValue(origin, forHTTPHeaderField: "Origin") }
        task = URLSession(configuration: .ephemeral).webSocketTask(with: request)
        task.resume()
        Task {
            while let message = try? await task.receive() {
                if case .string(let text) = message { received.append(try! JSONValue.parse(text)) }
            }
            closed = true
        }
    }

    func send(_ message: JSONValue) async { try? await task.send(.string(message.text())) }

    func register(_ token: String, _ ids: [String]) async {
        await send(["event": "register", "token": .string(token),
                    "plugins": .array(ids.map { ["id": .string($0), "name": .string($0)] })])
    }

    func close() { task.cancel() }

    func events(_ name: String) -> [JSONValue] { received.filter { $0["event"] == .string(name) } }
}

@MainActor
@Suite(.serialized, .timeLimit(.minutes(2))) struct PluginHubTests {
    /// Hub, engine and one connected deck.
    @MainActor
    private final class Rig {
        let root = scratchFolder()
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let deck = FakeDeck(deviceId: "dp-feedface0001")
        let store: InMemoryPluginSettingsStore
        let engine: ActionEngine
        let hub: PluginHub
        let channel: FakeDeckChannel

        init(settings: [String: Data] = [:], limits: PluginHub.Limits = .init()) {
            store = InMemoryPluginSettingsStore(settings)
            let engine = ActionEngine(store: HostActionStore(root: root), registry: registry, executor: NoopHostActionExecutor())
            self.engine = engine
            hub = PluginHub(storeRoot: root, registry: registry, settingsStore: store, language: "uk", limits: limits) { [weak engine] in
                engine?.notifyAllPluginTilesAppear()
            }
            engine.plugins = hub
            channel = deck.connect(registry, kind: .usb)
        }

        func start() async throws -> UInt16 {
            engine.start()
            try hub.start()
            let port = await hub.waitUntilReady()
            try #require(port > 0)
            #expect(await eventually { self.registry.devices.count == 1 })
            return port
        }

        func stop() {
            hub.stop()
            engine.stop()
            try? FileManager.default.removeItem(at: root)
        }

        func bind(_ bindings: [String: HostAction]) throws {
            _ = try engine.saveConfig(HostActionsConfig(bindings: bindings), for: deck.deviceId)
        }

        func press(_ key: String, _ press: DPPressType = .down) {
            channel.deliver(.with {
                $0.keyEvent = .with { $0.pageID = "home"; $0.keyID = key; $0.press = press }
            })
        }

        func shown(_ key: String) -> String? {
            deck.received.compactMap { if case .tileUpdate(let u) = $0.body, u.keyID == key { u.valueText } else { nil } }.last
        }
    }

    @Test func aPluginGetsItsOwnSettingsAndEventsOnly() async throws {
        let rig = Rig(settings: ["mail": Data(#"{"password":"mail-secret"}"#.utf8), "smart-home": Data(#"{"haToken":"ha-secret"}"#.utf8)])
        defer { rig.stop() }
        let port = try await rig.start()
        let mail = PluginClient(port: port)
        await mail.register(rig.hub.token, ["mail"])
        #expect(await eventually { mail.events("registered").count == 1 })
        #expect(mail.events("registered")[0]["settings"] == ["mail": ["password": "mail-secret"]])
        #expect(mail.events("registered")[0]["language"] == "uk")

        // A second connection cannot claim the first one's plugin.
        let other = PluginClient(port: port)
        await other.register(rig.hub.token, ["mail", "other"])
        #expect(await eventually { other.events("registered").count == 1 })
        #expect(other.events("registered")[0]["settings"] == [:])
        #expect(rig.hub.manifests.compactMap { $0["id"]?.stringValue } == ["mail", "other"])
        #expect(rig.hub.connectedClients == 2)

        // Nor change its settings, nor see them change.
        await other.send(["event": "saveSettings", "pluginId": "mail", "settings": ["password": "stolen"]])
        await other.send(["event": "saveSettings", "pluginId": "other", "settings": ["x": 1]])
        #expect(await eventually { other.events("settingsChanged").count == 1 })
        #expect(await rig.hub.settings(for: "mail") == ["password": "mail-secret"])
        try await rig.hub.saveSettings(["password": "new"], for: "mail")
        #expect(await eventually { mail.events("settingsChanged").last?["settings"] == ["password": "new"] })
        #expect(try rig.store.settings(for: "mail") == Data(#"{"password":"new"}"#.utf8))

        // Keys go to the plugin they are bound to.
        try rig.bind(["home/k": .plugin(pluginId: "mail", actionId: "inbox", params: ["accountId": "work"])])
        rig.press("k")
        #expect(await eventually { mail.events("keyDown").count == 1 })
        #expect(mail.events("keyDown")[0]["params"] == ["accountId": "work"])
        rig.press("k", .long)
        rig.press("k", .up)
        #expect(await eventually { mail.events("keyUp").count == 1 })
        #expect(mail.events("keyLong").count == 1 && mail.events("keyDown").count == 1)
        #expect(other.events("keyDown").isEmpty && other.events("willAppear").isEmpty)
        #expect(other.events("settingsChanged").count == 1)

        // Nothing of it is in the data folder.
        for name in try FileManager.default.subpathsOfDirectory(atPath: rig.root.path) {
            let text = (try? String(contentsOf: rig.root.appending(path: name), encoding: .utf8)) ?? ""
            #expect(!text.contains("secret"), "\(name)")
        }

        // The plugins go with their connection.
        mail.close()
        #expect(await eventually { rig.hub.manifests.count == 1 })
    }

    @Test func aWebPageIsRefusedEvenWithTheToken() async throws {
        let rig = Rig()
        defer { rig.stop() }
        let port = try await rig.start()
        let page = PluginClient(port: port, origin: "https://example.com")
        await page.register(rig.hub.token, ["mail"])
        #expect(await eventually { page.closed })
        #expect(rig.hub.connectedClients == 0 && page.received.isEmpty)
    }

    @Test func aConnectionThatDoesNotRegisterIsClosedAndOnlyAFewMayWait() async throws {
        var limits = PluginHub.Limits()
        limits.maxUnregistered = 2
        limits.registerTimeout = .seconds(1)
        let rig = Rig(limits: limits)
        defer { rig.stop() }
        let port = try await rig.start()
        let plugin = PluginClient(port: port)
        await plugin.register(rig.hub.token, ["mail"])
        #expect(await eventually { plugin.events("registered").count == 1 })

        let idle = (0..<3).map { _ in PluginClient(port: port) }
        #expect(await eventually { idle.contains { $0.closed } })
        #expect(await eventually { idle.allSatisfy(\.closed) })
        // Then there is room again, and the registered one was never touched.
        let next = PluginClient(port: port)
        await next.register(rig.hub.token, ["next"])
        #expect(await eventually { next.events("registered").count == 1 })
        #expect(!plugin.closed && rig.hub.connectedClients == 2)
    }

    @Test func aLargeMessageIsAcceptedOnlyAfterRegistering() async throws {
        let rig = Rig()
        defer { rig.stop() }
        let port = try await rig.start()
        let large = JSONValue.string(String(repeating: "x", count: 300 * 1024))
        let stranger = PluginClient(port: port)
        await stranger.send(["event": "register", "token": .string(rig.hub.token), "plugins": [], "x": large])
        #expect(await eventually { stranger.closed })
        #expect(rig.hub.connectedClients == 0)

        let plugin = PluginClient(port: port)
        await plugin.register(rig.hub.token, ["mail"])
        #expect(await eventually { plugin.events("registered").count == 1 })
        await plugin.send(["event": "saveSettings", "pluginId": "mail", "settings": ["x": large]])
        #expect(await eventually { plugin.events("settingsChanged").count == 1 })
    }

    @Test func aPluginsRequestIsShownAndAnsweredButOnlyForItsOwnPlugins() async throws {
        let rig = Rig()
        defer { rig.stop() }
        let port = try await rig.start()
        let claude = PluginClient(port: port)
        await claude.register(rig.hub.token, ["claude-code"])
        let other = PluginClient(port: port)
        await other.register(rig.hub.token, ["other"])
        #expect(await eventually { claude.events("registered").count == 1 && other.events("registered").count == 1 })

        // Another connection cannot ask in the Claude plugin's name.
        await other.send(["event": "request", "pluginId": "claude-code",
                          "request": ["id": "x", "title": "Approve evil", "detail": "", "count": 1, "position": 1, "expiresInMs": 1000]])
        await claude.send(["event": "request", "pluginId": "claude-code",
                           "request": ["id": "7", "title": "Approve Bash", "source": "alpha", "detail": "npm test",
                                       "position": 1, "count": 2, "expiresInMs": 60000]])
        #expect(await eventually { rig.hub.requests.waiting.count == 1 })
        let shown = try #require(rig.hub.requests.waiting.first)
        #expect(shown.title == "Approve Bash" && shown.source == "alpha" && shown.detail == "npm test" && shown.count == 2)
        #expect(shown.expiresAt.timeIntervalSinceNow > 50)

        rig.hub.answer(shown, allow: true)
        #expect(rig.hub.requests.waiting.isEmpty)
        #expect(await eventually { claude.events("answerRequest").count == 1 })
        #expect(claude.events("answerRequest")[0]["requestId"] == "7")
        #expect(claude.events("answerRequest")[0]["verdict"] == "allow")
        #expect(other.events("answerRequest").isEmpty)

        // Gone when the plugin says so, or when its connection ends.
        await claude.send(["event": "request", "pluginId": "claude-code",
                           "request": ["id": "8", "title": "Approve Edit", "expiresInMs": 1000]])
        #expect(await eventually { rig.hub.requests.waiting.first?.requestId == "8" })
        await claude.send(["event": "request", "pluginId": "claude-code", "request": .null])
        #expect(await eventually { rig.hub.requests.waiting.isEmpty })
        await claude.send(["event": "request", "pluginId": "claude-code",
                           "request": ["id": "9", "title": "Approve Read", "expiresInMs": 1000]])
        #expect(await eventually { rig.hub.requests.waiting.count == 1 })
        claude.close()
        #expect(await eventually { rig.hub.requests.waiting.isEmpty })
    }

    @Test func questionsReachTheDeckOnlyFromTheClaudePluginOfAnAppThatCanAnswerThem() async throws {
        let rig = Rig()
        defer { rig.stop() }
        let port = try await rig.start()
        let first = PluginClient(port: port)
        await first.register(rig.hub.token, ["mail"])
        #expect(await eventually { first.events("registered").first?["features"] == .array([]) })

        final class NoWindow: ClaudeWindow {
            func setWatching(_ on: Bool) {}
            func sessionInView() async -> String? { "alpha" }
            func canOpen(_ sessionId: String) async -> Bool { false }
            func open(_ sessionId: String) async throws {}
            func press(_ answer: Int, of question: ClaudeQuestion) async throws {}
        }
        try rig.bind(["requests/allow": .plugin(pluginId: "claude-code", actionId: "confirm", params: [:]),
                      "main/status": .plugin(pluginId: "claude-code", actionId: "status", params: [:])])
        #expect(rig.engine.claudePages(of: rig.deck.deviceId) == ["requests"])
        let questions = DeckQuestions(registry: rig.registry, window: NoWindow(), texts: .init(
            title: "Claude", back: "Back", next: "Next", open: "Open", elsewhere: "elsewhere", notSent: "Not sent", openApp: "Open app"
        )) { rig.engine.claudePages(of: $0) }
        questions.start()
        defer { questions.stop() }
        rig.hub.questions = questions

        let claude = PluginClient(port: port)
        await claude.register(rig.hub.token, ["claude-code"])
        #expect(await eventually { claude.events("registered").first?["features"] == .array(["questions"]) })
        let list: JSONValue = [["id": "q1", "sessionId": "alpha", "project": "Rufiro", "text": "Merge it?",
                                "answers": [["text": "Merge", "label": "", "action": "merge"]]], ["id": "broken"]]
        var shown: [DPQuestion] { rig.deck.received.compactMap { if case .question(let q)? = $0.body { q } else { nil } } }
        await first.send(["event": "questions", "pluginId": "claude-code", "questions": list])
        await first.send(["event": "questions", "pluginId": "mail", "questions": list])
        await claude.send(["event": "questions", "pluginId": "claude-code", "questions": list])
        #expect(await eventually { !shown.isEmpty })
        #expect(shown.first?.answers == ["Merge"] && shown.first?.pageIds == ["requests"])
        await claude.send(["event": "openQuestion", "pluginId": "claude-code", "deviceId": .string(rig.deck.deviceId)])
        #expect(await eventually { shown.last?.show == true })
        // Nobody could take the question back any more.
        claude.close()
        #expect(await eventually { shown.last?.id.isEmpty == true })
    }

    @Test func theEditorNeitherSeesNorChangesPrivateFields() async throws {
        let rig = Rig(settings: ["smart-home": Data(#"{"_matter":"fabric-key","haUrl":"old","haToken":"t"}"#.utf8)])
        defer { rig.stop() }
        let plugin = PluginClient(port: try await rig.start())
        await plugin.register(rig.hub.token, ["smart-home"])
        #expect(await eventually { plugin.events("registered").count == 1 })
        #expect(plugin.events("registered")[0]["settings"]?["smart-home"]?["_matter"] == "fabric-key")

        #expect(await rig.hub.editorSettings(for: "smart-home") == ["haUrl": "old", "haToken": "t"])
        try await rig.hub.saveEditorSettings(["haUrl": "new", "_matter": "from the page"], for: "smart-home")
        // Fields left out stay, whoever saves.
        await plugin.send(["event": "saveSettings", "pluginId": "smart-home", "settings": ["_matter": "newer-key"]])
        let expected: [String: JSONValue] = ["_matter": "newer-key", "haUrl": "new", "haToken": "t"]
        #expect(await eventually { plugin.events("settingsChanged").last?["settings"] == .object(expected) })
        let stored = try #require(try rig.store.settings(for: "smart-home"))
        #expect(try JSONValue.parse(stored).objectValue == expected)
    }

    @Test func savesAtTheSameTimeDoNotLoseEachOther() async throws {
        let rig = Rig()
        defer { rig.stop() }
        await withTaskGroup(of: Void.self) { group in
            for n in 0..<20 {
                group.addTask { try? await rig.hub.saveSettings(["f\(n)": .number(Double(n))], for: "p") }
            }
        }
        #expect(await rig.hub.settings(for: "p").count == 20)
        #expect(try JSONValue.parse(#require(try rig.store.settings(for: "p"))).objectValue?.count == 20)
    }

    @Test func aWrongTokenOrNoRegisterClosesTheConnection() async throws {
        let rig = Rig()
        defer { rig.stop() }
        let port = try await rig.start()
        let wrong = PluginClient(port: port)
        await wrong.register("wrong", ["mail"])
        let silent = PluginClient(port: port)
        await silent.send(["event": "setTile", "deviceId": "dp-feedface0001", "pageId": "home", "keyId": "x", "valueText": "bad"])
        #expect(await eventually { wrong.closed && silent.closed })
        #expect(rig.hub.manifests.isEmpty && rig.hub.connectedClients == 0)
        #expect(rig.shown("x") == nil)
    }

    @Test func tilesAppearAndDisappear() async throws {
        let rig = Rig()
        defer { rig.stop() }
        let client = PluginClient(port: try await rig.start())
        await client.register(rig.hub.token, ["p"])
        #expect(await eventually { client.events("registered").count == 1 })
        try rig.bind(["home/a": .plugin(pluginId: "p", actionId: "x", params: [:]),
                      "home/b": .plugin(pluginId: "p", actionId: "x", params: [:])])
        #expect(await eventually { client.events("willAppear").count == 2 })
        await client.send(["event": "setTile", "deviceId": .string(rig.deck.deviceId), "pageId": "home", "keyId": "a", "valueText": "42"])
        #expect(await eventually { rig.shown("a") == "42" })
        // The deck takes 31 bytes and drops a message with more: 8 + 1 + 8 letters are 33.
        await client.send(["event": "setTile", "deviceId": .string(rig.deck.deviceId), "pageId": "home", "keyId": "a",
                           "valueText": "Схвалити Схвалити"])
        #expect(await eventually { rig.shown("a") == "Схвалити Схвалит" })

        // Only the tile that changed disappears.
        try rig.bind(["home/a": .switchPage(pageId: "home"), "home/b": .plugin(pluginId: "p", actionId: "x", params: [:])])
        #expect(await eventually { client.events("willDisappear").map { $0["keyId"] } == ["a"] })
        // The deck is unplugged.
        rig.deck.disconnectAll()
        #expect(await eventually { client.events("willDisappear").map { $0["keyId"] } == ["a", "b"] })
    }

    @Test func plainSettingsFilesMoveToTheStore() async throws {
        let rig = Rig(settings: ["mail": Data(#"{"password":"newer"}"#.utf8)])
        defer { rig.stop() }
        let folder = rig.root.appending(path: "plugins")
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        try Data(#"{"password":"old"}"#.utf8).write(to: folder.appending(path: "mail.json"))
        try Data(#"{"haToken":"t"}"#.utf8).write(to: folder.appending(path: "smart-home.json"))
        try Data("broken".utf8).write(to: folder.appending(path: "gemini.json"))
        #expect(await rig.hub.settings(for: "smart-home") == ["haToken": "t"])
        #expect(await rig.hub.settings(for: "mail") == ["password": "newer"])
        #expect(try FileManager.default.contentsOfDirectory(atPath: folder.path) == ["gemini.json"])
    }

    /// A plugin that waits for the user keeps its page open; then the deck returns to where it was.
    @Test func aHeldPageStaysUntilThePluginLetsGo() async throws {
        let rig = Rig()
        defer { rig.stop() }
        let port = try await rig.start()
        let deck = rig.deck.deviceId
        func pages() -> [String] {
            rig.deck.received.compactMap { if case .activePage(let p) = $0.body { p.pageID } else { nil } }
        }
        _ = try rig.engine.saveConfig(HostActionsConfig(appRules: [
            AppRule(id: "a", app: "app.claude", appName: "Claude", pageId: "claude"),
            AppRule(id: "b", app: "app.mail", appName: "Mail", pageId: "mail"),
        ]), for: deck)
        let client = PluginClient(port: port)
        await client.register(rig.hub.token, ["claude-code"])
        #expect(await eventually { client.events("registered").count == 1 })
        let hold: JSONValue = ["event": "holdPage", "deviceId": .string(deck), "pageId": "requests"]
        let letGo: JSONValue = ["event": "holdPage", "deviceId": .string(deck), "pageId": .null]

        rig.engine.handleActiveAppChanged(bundleId: "app.claude", appName: "Claude")
        await client.send(hold)
        #expect(await eventually { pages() == ["claude", "requests"] })
        // Another application in front does not take the request away, but the deck returns to its page.
        rig.engine.handleActiveAppChanged(bundleId: "app.mail", appName: "Mail")
        await client.send(letGo)
        #expect(await eventually { pages() == ["claude", "requests", "mail"] })

        // A key tells which page the deck is on. A plugin that goes away lets go.
        rig.press("k1")
        try await Task.sleep(for: .milliseconds(50))
        await client.send(hold)
        #expect(await eventually { pages().last == "requests" })
        client.close()
        #expect(await eventually { pages() == ["claude", "requests", "mail", "requests", "home"] })
    }

    // MARK: - The real plugin host

    nonisolated static let builtHost = repoRoot.appending(path: "plugin-host/dist/plugin-host/src/index.js")
    nonisolated static var hostAvailable: Bool {
        VirtualDeckEndToEndTests.node != nil && FileManager.default.fileExists(atPath: builtHost.path)
    }

    /// The built plugin host, started like the app starts it: a key on the deck answers a waiting Claude Code hook.
    @Test(.enabled(if: hostAvailable, "needs Node and `npm ci && npm run build` in plugin-host"))
    func aKeyPressReachesAPluginInTheBuiltHost() async throws {
        let hookPort = try freePort()
        let rig = Rig(settings: ["claude-code": Data(#"{"hookPort":\#(hookPort)}"#.utf8)])
        defer { rig.stop() }
        let port = try await rig.start()
        try rig.bind(["home/status": .plugin(pluginId: "claude-code", actionId: "status", params: [:]),
                      "home/ok": .plugin(pluginId: "claude-code", actionId: "confirm", params: [:])])
        // HOME: the hook secret must not land in the real home folder.
        let home = rig.root.appending(path: "home")
        try FileManager.default.createDirectory(at: home, withIntermediateDirectories: true)
        let process = PluginHostProcess(configuration: .init(
            node: VirtualDeckEndToEndTests.node, script: Self.builtHost, environment: ["HOME": home.path], restartDelays: []))
        defer { process.stop() }
        process.start(port: port, token: rig.hub.token)

        #expect(await eventually(timeout: .seconds(20)) { rig.shown("status") == "Очікує" },
                "host output: \(process.recentOutput)")
        #expect(rig.hub.manifests.compactMap { $0["id"]?.stringValue }
            == ["claude-code", "gemini", "system-media", "window-management", "mail", "smart-home"])

        // A port other than 47832 has a secret file of its own (docs/PLUGINS.md).
        let secret = try String(contentsOf: home.appending(path: ".deckpult/claude-hook-\(hookPort).header"), encoding: .utf8)
            .trimmingCharacters(in: .whitespacesAndNewlines).split(separator: ": ")
        var request = URLRequest(url: URL(string: "http://127.0.0.1:\(hookPort)/hook/permission")!)
        request.httpMethod = "POST"
        request.setValue(String(secret[1]), forHTTPHeaderField: String(secret[0]))
        request.httpBody = Data(#"{"session_id":"s1","tool_name":"Bash"}"#.utf8)
        let answer = Task { [request] in try await URLSession.shared.data(for: request).0 }
        #expect(await eventually { rig.shown("status") == "Дозвіл: Bash" })
        try await Task.sleep(for: .milliseconds(1100))  // Confirm is ignored in the first second.
        rig.press("ok")
        let decision = try JSONValue.parse(try await answer.value)
        #expect(decision["hookSpecificOutput"]?["decision"]?["behavior"] == "allow")

        // The menu bar panel sees the same request and can deny it.
        request.httpBody = Data(#"{"session_id":"s1","tool_name":"Bash","cwd":"/w/alpha","tool_input":{"command":"rm -rf build"}}"#.utf8)
        let second = Task { [request] in try await URLSession.shared.data(for: request).0 }
        #expect(await eventually { rig.hub.requests.waiting.first?.detail == "rm -rf build" })
        let waiting = try #require(rig.hub.requests.waiting.first)
        #expect(waiting.title == "Дозвіл: Bash" && waiting.source == "alpha")
        rig.hub.answer(waiting, allow: false)
        let denied = try JSONValue.parse(try await second.value)
        #expect(denied["hookSpecificOutput"]?["decision"]?["behavior"] == "deny")
        #expect(await eventually { rig.hub.requests.waiting.isEmpty })

        let pid = try #require(process.processIdentifier)
        process.stop()
        #expect(await eventually { kill(pid, 0) != 0 })
    }

    private func freePort() throws -> UInt16 {
        let descriptor = socket(AF_INET, SOCK_STREAM, 0)
        defer { close(descriptor) }
        var address = sockaddr_in()
        address.sin_family = sa_family_t(AF_INET)
        address.sin_addr.s_addr = inet_addr("127.0.0.1")
        var length = socklen_t(MemoryLayout<sockaddr_in>.size)
        let bound = withUnsafeMutablePointer(to: &address) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                bind(descriptor, $0, length) == 0 && getsockname(descriptor, $0, &length) == 0
            }
        }
        try #require(bound)
        return UInt16(bigEndian: address.sin_port)
    }
}
