import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import Foundation
import Testing

@MainActor
final class BridgeRig {
    let rig: Rig
    let bridge: EditorBridge
    var posted: [JSONValue] = []
    var forgottenKeys: [String] = []
    var nextId = 1
    var light = false
    var tiles: [DPTileUpdate] = []

    init(records: [DeckRecord] = [DeckRecord(deviceId: "dp-a1b2c3d4e5f6")]) {
        let rig = Rig(records: records)
        self.rig = rig
        var posted: (JSONValue) -> Void = { _ in }
        var forget: (String) -> Void = { _ in }
        var isLight: () -> Bool = { false }
        var tiles: () -> [DPTileUpdate] = { [] }
        bridge = EditorBridge(
            sync: rig.sync, info: .init(appVersion: "1.2.3", language: "de"),
            isLight: { _ in isLight() }, tiles: { _ in tiles() }, forgetKey: { forget($0) }, post: { posted(try! JSONValue.parse($0)) })
        posted = { [unowned self] in self.posted.append($0) }
        isLight = { [unowned self] in self.light }
        tiles = { [unowned self] in self.tiles }
        forget = { [unowned self] in self.forgottenKeys.append($0) }
    }

    /// Sends a request and waits for its answer.
    func call(_ method: String, _ params: JSONValue? = nil) async -> JSONValue {
        let id = nextId
        nextId += 1
        var request: [String: JSONValue] = ["id": .number(Double(id)), "method": .string(method)]
        if let params { request["params"] = params }
        bridge.receive(JSONValue.object(request).text())
        _ = await eventually { self.posted.contains { $0["id"] == .number(Double(id)) } }
        return posted.first { $0["id"] == .number(Double(id)) } ?? .null
    }

    func events(_ name: String) -> [JSONValue] {
        posted.filter { $0["event"] == .string(name) }
    }
}

@MainActor
@Suite(.timeLimit(.minutes(1))) struct BridgeTests {
    let deviceId: JSONValue = "dp-a1b2c3d4e5f6"

    @Test func appInfoOpensTheEventStream() async throws {
        let b = BridgeRig()
        b.bridge.select("dp-a1b2c3d4e5f6")
        try b.rig.sync.rename("dp-a1b2c3d4e5f6", to: "Before")
        #expect(b.posted.isEmpty, "no events before app.info")

        let info = await b.call("app.info")
        #expect(info["result"] == ["platform": "macos", "appVersion": "1.2.3", "language": "de"])
        try b.rig.sync.rename("dp-a1b2c3d4e5f6", to: "After")
        #expect(b.events("devices.changed").count == 1)
        b.bridge.select("dp-a1b2c3d4e5f6")
        #expect(b.events("device.select").last?["params"] == ["deviceId": "dp-a1b2c3d4e5f6"])

        b.bridge.pageLoaded()
        try b.rig.sync.rename("dp-a1b2c3d4e5f6", to: "Again")
        #expect(b.events("devices.changed").count == 1)
    }

    @Test func theEditorLearnsWhetherADeckIsLight() async throws {
        let b = BridgeRig()
        _ = await b.call("app.info")
        func light(_ devices: JSONValue?) -> JSONValue? {
            guard case .array(let decks) = devices else { return nil }
            return decks.first?["light"]
        }
        #expect(light(await b.call("devices.list")["result"]?["devices"]) == false)
        b.light = true
        b.bridge.appearanceChanged()
        #expect(light(b.events("devices.changed").last?["params"]?["devices"]) == true)
    }

    @Test func liveValuesGoToTheEditorForTheDeckItShows() async throws {
        let b = BridgeRig()
        _ = await b.call("app.info")
        b.tiles = [.with { $0.pageID = "desk"; $0.keyID = "cpu"; $0.valueText = "29%"; $0.progress = 0.5 }]
        b.bridge.tilesChanged("dp-a1b2c3d4e5f6")  // nobody asked yet
        let answer = await b.call("tiles.get", ["deviceId": deviceId])
        #expect(answer["result"] == ["tiles": [["pageId": "desk", "keyId": "cpu", "valueText": "29%", "progress": .number(0.5)]]])
        #expect(await b.call("tiles.get", ["deviceId": deviceId, "x": 1])["error"]?["code"] == "bad_request")

        b.tiles = [.with { $0.pageID = "desk"; $0.keyID = "mic"; $0.toggleState = true; $0.bgColor = 5; $0.iconID = "sym:mute"; $0.label = "Off" }]
        b.bridge.tilesChanged("dp-000000000002")
        for _ in 0..<3 { b.bridge.tilesChanged("dp-a1b2c3d4e5f6") }
        #expect(await eventually { !b.events("tiles.changed").isEmpty })
        #expect(b.events("tiles.changed").map { $0["params"] } == [[
            "deviceId": deviceId,
            "tiles": [["pageId": "desk", "keyId": "mic", "on": true, "bgColor": 5, "iconId": "sym:mute", "label": "Off"]],
        ]])

        b.bridge.tilesChanged("dp-a1b2c3d4e5f6")
        b.bridge.close()
        try await Task.sleep(for: .milliseconds(250))
        #expect(b.events("tiles.changed").count == 1)
    }

    @Test func smartHomeOpensOnceThePageIsThere() async throws {
        let b = BridgeRig()
        b.bridge.openSmartHome()
        #expect(b.posted.isEmpty)
        _ = await b.call("app.info")
        #expect(b.events("home.open").isEmpty, "the editor drops events until it has this answer")
        _ = await b.call("devices.list")
        #expect(b.events("home.open").count == 1)
        b.bridge.openSmartHome()
        #expect(b.events("home.open").count == 2)
        b.bridge.pageLoaded()
        _ = await b.call("app.info")
        _ = await b.call("devices.list")
        #expect(b.events("home.open").count == 2, "asked for once, opened once")
    }

    @Test func readyMadePagesOpenOnceThePageIsThere() async throws {
        let b = BridgeRig()
        b.bridge.openPresets()
        #expect(b.posted.isEmpty)
        _ = await b.call("app.info")
        _ = await b.call("devices.list")
        #expect(b.events("presets.open").count == 1)
        #expect(b.events("home.open").isEmpty)
        _ = await b.call("devices.list")
        #expect(b.events("presets.open").count == 1)
    }

    @Test func devicesListHasEveryKnownDeck() async throws {
        let b = BridgeRig(records: [
            DeckRecord(deviceId: "dp-a1b2c3d4e5f6", name: "Desk",
                       hello: .with { $0.deviceID = "dp-a1b2c3d4e5f6"; $0.boardID = "esp32-2424s012"; $0.width = 240
                           $0.height = 240; $0.shape = .round; $0.firmwareVersion = "0.3.0"; $0.capabilities.ble = true }),
            DeckRecord(deviceId: "dp-000000000002"),
        ])
        b.bridge.select("dp-000000000002")
        let answer = await b.call("devices.list")
        guard case .array(let devices)? = answer["result"]?["devices"] else {
            Issue.record("no devices in \(answer.text())")
            return
        }
        #expect(answer["result"]?["selected"] == "dp-000000000002")
        #expect(devices.count == 2)
        let desk = try #require(devices.first { $0["deviceId"] == deviceId })
        #expect(desk == [
            "deviceId": "dp-a1b2c3d4e5f6", "name": "Desk", "boardId": "esp32-2424s012", "width": 240, "height": 240,
            "shape": "round", "usbHid": false, "ble": true, "wifi": false, "connected": false, "link": nil,
            "firmwareVersion": "0.3.0", "firmwareMismatch": false, "light": false,
            "sync": ["state": "none", "progress": nil, "error": nil],
        ])
    }

    @Test func layoutSaveGetSendAndEvents() async throws {
        let b = BridgeRig()
        _ = await b.call("app.info")
        let layout: JSONValue = [
            "format": 1, "layoutId": nil, "revision": 0, "startPageId": "home",
            "pages": [["pageId": "home", "name": "Home", "cols": 3, "rows": 2,
                       "tiles": [["keyId": "a", "colSpan": 1, "rowSpan": 1, "kind": "TILE_KIND_HID", "label": "Hi"]]]],
        ]
        let saved = await b.call("layout.save", ["deviceId": deviceId, "layout": layout])
        let stored = try #require(saved["result"]?["layout"])
        #expect(stored["layoutId"]?.stringValue.flatMap(UUID.init(uuidString:)) != nil)
        #expect(stored["revision"] == 0)

        let got = await b.call("layout.get", ["deviceId": deviceId])
        #expect(got["result"]?["layout"] == stored)
        #expect(got["result"]?["sync"] == ["state": "draft", "progress": nil, "error": nil])

        let sent = await b.call("layout.send", ["deviceId": deviceId])
        #expect(sent["result"] == [:])
        #expect(b.events("sync.changed").last?["params"]?["sync"]?["state"] == "pending")

        // The deck connects: the layout goes out, the editor follows the progress.
        let deck = FakeDeck(layout: .init(layoutId: "default", revision: 0, startPageId: "", pages: [page("x")]))
        deck.connect(b.rig.registry)
        #expect(await eventually { b.events("sync.changed").last?["params"]?["sync"]?["state"] == "synced" })
        #expect(b.events("sync.changed").contains { $0["params"]?["sync"]?["state"] == "sending" })
        #expect(b.events("devices.changed").last?["params"]?["devices"].map { devices in
            if case .array(let list) = devices { list.first?["connected"] == true } else { false }
        } == true)
    }

    @Test func pullsArriveAsLayoutChanged() async throws {
        let b = BridgeRig()
        _ = await b.call("app.info")
        let deck = FakeDeck(layout: .init(layoutId: theirId, revision: 3, startPageId: "", pages: [page("x")]))
        deck.connect(b.rig.registry)
        #expect(await eventually { !b.events("layout.changed").isEmpty })
        let event = try #require(b.events("layout.changed").first)
        #expect(event["params"]?["deviceId"] == deviceId)
        #expect(event["params"]?["layout"]?["layoutId"] == .string(theirId))
        #expect(event["params"]?["layout"]?["revision"] == 3)
    }

    @Test func badRequestsAreRefused() async throws {
        let b = BridgeRig()
        func code(_ answer: JSONValue) -> String? { answer["error"]?["code"]?.stringValue }
        #expect(code(await b.call("nope")) == "unknown_method")
        #expect(code(await b.call("layout.get")) == "bad_request")
        #expect(code(await b.call("layout.get", ["deviceId": "DP-A1B2C3D4E5F6"])) == "bad_request")
        #expect(code(await b.call("layout.get", ["deviceId": deviceId, "extra": 1])) == "bad_request")
        #expect(code(await b.call("layout.get", ["deviceId": 5])) == "bad_request")
        #expect(code(await b.call("layout.get", ["deviceId": "dp-000000000009"])) == "not_found")
        #expect(code(await b.call("app.info", ["x": 1])) == "bad_request")
        #expect(code(await b.call("layout.save", ["deviceId": deviceId, "layout": ["format": 2, "pages": []]])) == "invalid_layout")
        #expect(code(await b.call("layout.save", ["deviceId": deviceId, "layout": ["format": 1, "pages": []]])) == "invalid_layout")
        #expect(code(await b.call("layout.send", ["deviceId": deviceId])) == "not_found", "no document yet")
        #expect(code(await b.call("layout.resolve", ["deviceId": deviceId, "keep": "both"])) == "bad_request")
        #expect(code(await b.call("device.rename", ["deviceId": deviceId, "name": .string(String(repeating: "x", count: 41))])) == "bad_request")
        #expect(code(await b.call("device.rename", ["deviceId": deviceId, "name": "a\nb"])) == "bad_request")
        #expect(code(await b.call("icon.get", ["iconId": "../x"])) == "bad_request")
        #expect(code(await b.call("icon.get", ["iconId": "i-00000000000000000000"])) == "not_found")
        #expect(code(await b.call("icon.put", ["data": "%%%"])) == "invalid_icon")
        #expect(code(await b.call("icon.put", ["data": .string(Data([1, 2, 3]).base64EncodedString())])) == "invalid_icon")

        // Not answerable: dropped. Params of the wrong type: bad_request with the id echoed.
        let before = b.posted.count
        b.bridge.receive("not json")
        b.bridge.receive(#"{"method":"app.info"}"#)
        b.bridge.receive(#"{"id":true,"method":"app.info"}"#)
        #expect(b.posted.count == before)
        b.bridge.receive(#"{"id":"abc","method":"layout.get","params":[1]}"#)
        #expect(b.posted.last == ["id": "abc", "error": ["code": "bad_request", "detail": "params is not an object"]])
    }

    @Test func renameIcons() async throws {
        let b = BridgeRig()
        #expect(await b.call("device.rename", ["deviceId": deviceId, "name": "  Desk  "])["result"] == [:])
        #expect(b.rig.sync.deck("dp-a1b2c3d4e5f6")?.name == "Desk")
        #expect(await b.call("device.rename", ["deviceId": deviceId, "name": " "])["result"] == [:])
        #expect(b.rig.sync.deck("dp-a1b2c3d4e5f6")?.customName == nil)

        let data = JSONValue.string(bigIcon.value.base64EncodedString())
        let put = await b.call("icon.put", ["data": data])
        #expect(put["result"] == ["iconId": .string(bigIcon.key)])
        let get = await b.call("icon.get", ["iconId": .string(bigIcon.key)])
        #expect(get["result"] == ["data": data])
    }

    @Test func forgetDeletesTheWifiKeyAndIsBusyWhileConnected() async throws {
        let b = BridgeRig()
        let deck = FakeDeck()
        deck.connect(b.rig.registry)
        #expect(await eventually { b.rig.sync.deck("dp-a1b2c3d4e5f6")?.connected == true })
        #expect(await b.call("device.forget", ["deviceId": deviceId])["error"]?["code"] == "busy")
        #expect(b.forgottenKeys.isEmpty)

        deck.disconnectAll()
        #expect(await eventually { b.rig.sync.deck("dp-a1b2c3d4e5f6")?.connected == false })
        #expect(await b.call("device.forget", ["deviceId": deviceId])["result"] == [:])
        #expect(b.forgottenKeys == ["dp-a1b2c3d4e5f6"])
        #expect(b.rig.sync.deck("dp-a1b2c3d4e5f6") == nil)
        #expect(await b.call("device.forget", ["deviceId": deviceId])["error"]?["code"] == "not_found")
    }
}
