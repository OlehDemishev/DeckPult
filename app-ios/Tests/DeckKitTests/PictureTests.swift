#if canImport(AppKit)
import AppKit
import DeckPultProtocol
import SwiftProtobuf
import SwiftUI
import Testing
@testable import DeckKit
@testable import DeckUI

/// Pictures of the screens at the sizes of real devices, without a simulator: `DECK_PICTURES=<folder> DECK_LAYOUT=<file> swift
/// test --filter PictureTests`. The file is a layout as the Mac app stores it (docs/EDITOR.md); its field "values" may hold
/// TileUpdates.
@MainActor @Suite struct PictureTests {
    private struct Device {
        var name: String
        var size: CGSize
        var safe: EdgeInsets
    }

    private static let devices = [
        Device(name: "ipad", size: CGSize(width: 1133, height: 744), safe: EdgeInsets(top: 24, leading: 0, bottom: 20, trailing: 0)),
        Device(name: "ipad-upright", size: CGSize(width: 744, height: 1133), safe: EdgeInsets(top: 24, leading: 0, bottom: 20, trailing: 0)),
        Device(name: "phone", size: CGSize(width: 440, height: 956), safe: EdgeInsets(top: 62, leading: 0, bottom: 34, trailing: 0)),
        Device(name: "phone-flat", size: CGSize(width: 956, height: 440), safe: EdgeInsets(top: 0, leading: 62, bottom: 20, trailing: 62)),
        Device(name: "mini", size: CGSize(width: 375, height: 812), safe: EdgeInsets(top: 50, leading: 0, bottom: 34, trailing: 0)),
        Device(name: "mini-flat", size: CGSize(width: 812, height: 375), safe: EdgeInsets(top: 0, leading: 50, bottom: 21, trailing: 50)),
    ]

    @Test(.enabled(if: ProcessInfo.processInfo.environment["DECK_PICTURES"] != nil))
    func drawsEveryPage() async throws {
        let environment = ProcessInfo.processInfo.environment
        let folder = URL(filePath: try #require(environment["DECK_PICTURES"]), directoryHint: .isDirectory)
        let file = try Data(contentsOf: URL(filePath: try #require(environment["DECK_LAYOUT"])))
        let json = try #require(try JSONSerialization.jsonObject(with: file) as? [String: Any])
        let messages = { (key: String) in try (json[key] as? [Any] ?? []).map { try JSONSerialization.data(withJSONObject: $0) } }
        var options = JSONDecodingOptions()
        options.ignoreUnknownFields = true
        let pages = try messages("pages").map { try DPPage(jsonUTF8Data: $0, options: options) }

        let computer = try await TestComputer()
        defer { computer.server.stop() }
        let deck = Deck(store: MemoryPairingStore(Pairing(deviceId: TestComputer.deviceId, key: TestComputer.key, host: "127.0.0.1", port: computer.port)))
        deck.start()
        defer { deck.stop() }
        try await Task.sleep(for: .seconds(1))
        computer.send(pages: pages, start: json["startPageId"] as? String ?? pages[0].pageID)
        computer.send(.tileUpdate(.with { ($0.pageID, $0.keyID, $0.progress) = ("@side", "volume", 0.6) }))
        for value in try messages("values") { computer.send(.tileUpdate(try DPTileUpdate(jsonUTF8Data: value))) }
        try await Task.sleep(for: .seconds(1))
        #expect(deck.layout?.pages.count == pages.count)
        for light in [false, true] {
            deck.setLight(light)
            for device in Self.devices {
                let metrics = Metrics(size: device.size, safe: device.safe)
                let name = { (what: String) in folder.appending(path: "\(device.name)-\(what)\(light ? "-light" : "").png") }
                let texts = Texts(language: "uk")
                try draw(PairingView(deck: deck, strings: texts).frame(width: device.size.width, height: device.size.height)
                    .background(light ? .white : .black).environment(\.colorScheme, light ? .light : .dark), to: name("pairing"))
                let question = DPQuestion.with {
                    ($0.id, $0.title, $0.source, $0.back) = ("q", "Claude", "DeckPult · 1/1", "Назад")
                    ($0.text, $0.answers) = ("Влити зміни?", ["Так", "Пізніше"])
                }
                try draw(QuestionView(deck: deck, question: question, metrics: metrics, palette: Palette(light: light)), to: name("question"))
                // A page on its way out of a tile.
                if let first = deck.page("desk"), let index = first.tiles.firstIndex(where: { $0.kind == .folder && !$0.targetPageID.isEmpty }) {
                    deck.show("desk")
                    let hands = Hands(deck: deck, metrics: metrics)
                    let arrangement = hands.arrangement(first)
                    let tile = arrangement.cells.first { $0.tile == index }.map { hands.frame($0, in: arrangement) }
                    deck.show(first.tiles[index].targetPageID)
                    (hands.zoom, hands.open) = (.init(top: deck.pageId, below: "desk", tile: tile), 0.5)
                    try draw(DeckView(deck: deck, hands: hands, strings: texts, showPages: {}), to: name("opening"))
                }
                for page in pages where !light || page.pageID == pages[0].pageID {
                    deck.show(page.pageID)
                    let hands = Hands(deck: deck, metrics: metrics)
                    try draw(DeckView(deck: deck, hands: hands, strings: Texts(language: deck.language), showPages: {}),
                             to: folder.appending(path: "\(device.name)-\(page.pageID)\(light ? "-light" : "").png"))
                }
            }
        }
    }

    private func draw(_ view: some View, to file: URL) throws {
        let renderer = ImageRenderer(content: view)
        renderer.scale = 1
        let image = try #require(renderer.cgImage)
        try NSBitmapImageRep(cgImage: image).representation(using: .png, properties: [:])?.write(to: file)
    }
}
#endif
