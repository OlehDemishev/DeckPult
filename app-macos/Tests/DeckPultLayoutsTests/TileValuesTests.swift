import DeckPultLink
import DeckPultProtocol
import Foundation
import Testing

@MainActor
@Suite(.timeLimit(.minutes(1))) struct TileValuesTests {
    @Test func theRegistryKnowsWhatTheTilesShowAsLongAsTheDeckDoes() async throws {
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let deck = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        var changes = 0
        registry.onTileValues = { if $0 == deck.deviceId { changes += 1 } }
        func update(_ pageId: String = "home", _ fill: (inout DPTileUpdate) -> Void) throws {
            var tile = DPTileUpdate.with { $0.pageID = pageId; $0.keyID = "a" }
            fill(&tile)
            try registry.send(.tileUpdate(tile), to: deck.deviceId)
        }
        #expect(throws: LinkError.self) { try update { $0.valueText = "lost" } }
        #expect(registry.tileValues.isEmpty)

        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 })
        try update { $0.valueText = "29%"; $0.progress = 0.25 }
        try update { $0.valueText = "30%"; $0.toggleState = true }
        try update { $0.valueText = "30%" }  // nothing new
        try update("@side") { $0.progress = 1 }
        #expect(changes == 2)
        let value = try #require(registry.tileValues[deck.deviceId]?["home/a"])
        #expect(registry.tileValues[deck.deviceId]?.count == 1)
        #expect(value.valueText == "30%" && value.progress == 0.25 && value.toggleState && !value.hasLabel)

        try registry.send(.layoutCommit(.with { $0.revision = 2 }), to: deck.deviceId)
        #expect(registry.tileValues[deck.deviceId] == nil && changes == 3)

        try update { $0.valueText = "31%" }
        registry.closeAll()
        #expect(registry.tileValues.isEmpty && changes == 5)
    }
}
