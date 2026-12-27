import DeckPultProtocol
import Foundation
import Testing
@testable import DeckKit
@testable import DeckUI

@Suite struct PartsTests {
    private let key = Data((0..<32).map { UInt8($0 * 7 & 0xFF | 0x80) })

    private func code(_ key: Data) -> String {
        key.base64EncodedString().replacing("+", with: "-").replacing("/", with: "_").replacing("=", with: "")
    }

    @Test func readsTheCodeOfTheComputer() throws {
        let pairing = try #require(Pairing(code: "http://Mac-mini.local:47800/#dp-0123456789ab.\(code(key))"))
        #expect(pairing == Pairing(deviceId: "dp-0123456789ab", key: key, host: "Mac-mini.local", port: 47800))
    }

    @Test(arguments: ["", "https://example.org", "http://mac:47800/", "http://mac:47800/#dp-0123456789ab.abc", "http://mac/#dp-0123456789ab",
                      "WIFI:S:net;T:WPA;P:pass;;"])
    func refusesOtherCodes(_ text: String) { #expect(Pairing(code: text) == nil) }

    @Test func refusesABrokenKeyOrId() {
        #expect(Pairing(code: "http://mac:47800/#dp-0123456789ab.\(code(key.dropLast()))") == nil)
        #expect(Pairing(code: "http://mac:47800/#xx-0123456789ab.\(code(key))") == nil)
    }

    private func page(cols: UInt32 = 0, rows: UInt32 = 0, _ tiles: [(UInt32, UInt32, UInt32, UInt32, DPTileKind)]) -> DPPage {
        .with {
            $0.pageID = "p"
            $0.mode = .grid
            $0.cols = cols
            $0.rows = rows
            $0.tiles = tiles.enumerated().map { index, tile in
                .with {
                    $0.keyID = "k\(index)"
                    ($0.col, $0.row, $0.colSpan, $0.rowSpan, $0.kind) = tile
                }
            }
        }
    }

    @Test func keepsTheEditorsPlacesWhenHeldTheSameWay() {
        let tiles: [(UInt32, UInt32, UInt32, UInt32, DPTileKind)] = [(0, 0, 2, 1, .widget), (4, 2, 1, 1, .hid)]
        let cells = Arrangement(page: page(cols: 5, rows: 3, tiles), rotation: 0, phone: false, upright: false)
        #expect((cells.cols, cells.rows) == (5, 3))
        #expect(cells.cells == [.init(tile: 0, col: 0, row: 0, cols: 2, rows: 1), .init(tile: 1, col: 4, row: 2, cols: 1, rows: 1)])
        let small = Arrangement(page: page(tiles), rotation: 0, phone: true, upright: false)
        #expect((small.cols, small.cells.count) == (4, 2), "no tile is lost on a smaller screen")
    }

    @Test(arguments: [(true, true), (false, true), (true, false)])
    func laysTheTilesOutAnewWithoutOverlap(phone: Bool, turnUpright: Bool) {
        let page = page(cols: 5, rows: 3, [(0, 1, 2, 2, .widget), (2, 0, 1, 1, .hid), (0, 0, 2, 1, .widget), (3, 0, 1, 1, .hid), (4, 0, 1, 1, .hid),
                                           (2, 1, 1, 1, .hid), (3, 1, 1, 1, .folder), (4, 1, 1, 1, .hid), (2, 2, 2, 1, .hid), (4, 2, 1, 1, .hid)])
        let result = Arrangement(page: page, rotation: turnUpright ? 0 : 90, phone: phone, upright: turnUpright)
        #expect(Set(result.cells.map(\.tile)) == Set(0..<10))
        let places = result.cells.flatMap { cell in (0..<cell.rows).flatMap { r in (0..<cell.cols).map { [cell.col + $0, cell.row + r] } } }
        #expect(Set(places).count == places.count)
        #expect(places.allSatisfy { $0[0] < result.cols && $0[1] < result.rows })
    }

    @Test func putsTheClockOnTopOfAnUprightPhone() throws {
        let page = page(cols: 5, rows: 3, [(0, 0, 1, 1, .hid), (1, 0, 2, 1, .widget), (3, 0, 1, 1, .hid)])
        let result = Arrangement(page: page, rotation: 0, phone: true, upright: true)
        #expect(result.cells.first { $0.tile == 1 } == .init(tile: 1, col: 0, row: 0, cols: 3, rows: 1))
    }

    @Test func tellsTheScreenAsIfItLay() {
        #expect(Arrangement.deckSize(width: 744, height: 1133) == (1133, 744))
        #expect(Arrangement.deckSize(width: 440, height: 956) == (782, 360))
    }

    @Test func readsMonths() throws {
        let month = try #require(MonthDay(value: "month:2026-12-27/0"))
        #expect((month.lead, month.days, month.day) == (1, 31, 27))  // 1 December 2026 is a Tuesday
        #expect(MonthDay(value: "month:2026-02-30/0") == nil)
        #expect(MonthDay(value: "12:41") == nil)
    }

    @Test func dialGoesInStepsAndStopsAtTheEnds() {
        var dial = Dial(from: 90, length: 200)
        #expect(dial.move(9) == 0)
        #expect(dial.move(10) == 1)
        #expect(dial.move(500) == 1)
        #expect(dial.level == 100)
        #expect(dial.move(-10) == -3)
        #expect(dial.level == 85)
        var plain = Dial(from: nil, length: 200)
        #expect(plain.move(-45) == -2)
        #expect(plain.level == nil)
    }

    @Test func springArrivesWithoutPassingItsTarget() {
        var (x, v) = (100.0, 0.0)
        for _ in 0..<120 {
            (x, v) = Motion.spring(x, v, after: 1 / 120, response: 0.4)
            #expect(x >= 0)
        }
        #expect(x < 0.01)
    }

    @Test func everySymbolOfTheEditorHasAPicture() throws {
        let file = URL(filePath: #filePath).appending(path: "../../../../editor/src/lib/icons/symbols.ts").standardized
        let source = try String(contentsOf: file, encoding: .utf8)
        let names = Set(source.matches(of: /['"]?([a-z_]+)['"]?:\s*\w+/).map { String($0.1) }).intersection(Symbols.names.keys)
        #expect(names.count > 40)
        #if canImport(AppKit)
        for (name, symbol) in Symbols.names { #expect(NSImage(systemSymbolName: symbol, accessibilityDescription: nil) != nil, "\(name): \(symbol)") }
        #endif
    }
}
#if canImport(AppKit)
import AppKit
#endif
