import DeckPultProtocol
import Foundation

/// Where a page's tiles go on this screen, in cells.
///
/// The editor places tiles for one position of the deck. Held that way the page looks as in the editor; turned the other
/// way its tiles are laid out anew in reading order, because their columns no longer exist.
public struct Arrangement: Equatable, Sendable {
    public struct Cell: Equatable, Sendable {
        /// Index in `Page.tiles`; also picks the colour of a tile without one.
        public var tile: Int
        public var col: Int
        public var row: Int
        public var cols: Int
        public var rows: Int
    }

    public var cols: Int
    public var rows: Int
    public var cells: [Cell]

    /// The screen as told to the computer: always as if it lay on its long side, in the editor's pixels, so that the
    /// editor shows the same grid (docs/EDITOR.md: 744 pixels on the short side of a large deck, 360 of a medium one).
    public static func deckSize(width: Double, height: Double) -> (width: Int, height: Int) {
        let short = max(1, min(width, height))
        let scale = short < 480 ? max(short / 360, 0.8) : max(short / 744, 1)
        return (Int((max(width, height) / scale).rounded()), Int((short / scale).rounded()))
    }

    /// The grid of a page that names none (`autoGrid` in editor/src/lib/geometry/screen.ts).
    static func automatic(phone: Bool, upright: Bool) -> (cols: Int, rows: Int) {
        let (major, minor) = phone ? (4, 3) : (5, 3)
        return upright ? (minor, major) : (major, minor)
    }

    /// - Parameters:
    ///   - rotation: `LayoutBegin.rotation`: at 90 and 270 the pages were made for an upright deck.
    ///   - phone: a small screen: three columns when upright, else four.
    public init(page: DPPage, rotation: UInt32, phone: Bool, upright: Bool) {
        let tiles = page.tiles.enumerated().map { index, tile in
            Cell(tile: index, col: Int(tile.col), row: Int(tile.row), cols: tile.colSpan >= 2 ? 2 : 1, rows: tile.rowSpan >= 2 ? 2 : 1)
        }
        if page.mode == .singleWidget {
            self.init(cols: 1, rows: 1, cells: tiles.prefix(1).map { Cell(tile: $0.tile, col: 0, row: 0, cols: 1, rows: 1) })
            return
        }
        let madeUpright = rotation % 180 != 0
        let isGrid = page.mode == .grid || page.mode == .unspecified
        if madeUpright == upright, isGrid {
            let auto = Self.automatic(phone: phone, upright: upright)
            let cols = page.cols == 0 ? auto.cols : min(8, Int(page.cols))
            let rows = page.rows == 0 ? auto.rows : min(8, Int(page.rows))
            // Pages made for a larger deck may not fit: then all tiles are laid out anew, too.
            if tiles.allSatisfy({ $0.col + $0.cols <= cols && $0.row + $0.rows <= rows }) {
                self.init(cols: cols, rows: rows, cells: tiles)
                return
            }
        }
        // A page of one tile, such as the calendar, fills the screen as it does in the editor.
        if tiles.count == 1 {
            self.init(cols: 1, rows: 1, cells: [Cell(tile: 0, col: 0, row: 0, cols: 1, rows: 1)])
            return
        }
        var order = isGrid ? tiles.sorted { ($0.row, $0.col) < ($1.row, $1.col) } : tiles
        var cols = upright ? (phone ? 3 : 4) : Self.automatic(phone: phone, upright: false).cols
        let least = upright ? (phone ? 5 : 4) : 3
        if cols == 3, let wide = order.firstIndex(where: { $0.cols == 2 && $0.rows == 1 && page.tiles[$0.tile].kind == .widget }) {
            // A clock two cells wide leaves a hole in three columns: it goes on top, over all of them.
            order.insert(order.remove(at: wide), at: 0)
            order[0].cols = 3
        }
        var packed = Self.pack(order, cols: cols)
        while packed.rows > (upright ? 8 : 5), cols < 8 {
            cols += 1
            packed = Self.pack(order, cols: cols)
        }
        self.init(cols: cols, rows: max(least, packed.rows), cells: packed.cells)
    }

    private init(cols: Int, rows: Int, cells: [Cell]) {
        self.cols = cols
        self.rows = rows
        self.cells = cells
    }

    /// Every tile takes the first free place from the top.
    private static func pack(_ tiles: [Cell], cols: Int) -> (rows: Int, cells: [Cell]) {
        var taken: Set<Int> = []
        var rows = 0
        let cells = tiles.map { tile in
            var cell = tile
            var at = 0
            let places = { (at: Int) in
                (0..<cell.rows).flatMap { r in (0..<cell.cols).map { at + r * cols + $0 } }
            }
            while at % cols + cell.cols > cols || !taken.isDisjoint(with: places(at)) { at += 1 }
            taken.formUnion(places(at))
            cell.col = at % cols
            cell.row = at / cols
            rows = max(rows, cell.row + cell.rows)
            return cell
        }
        // A wide widget takes the free column beside it: with three columns there is often one.
        return (rows, cells.map { cell in
            guard cell.cols == 2, cell.rows == 1, cell.col + 2 == cols - 1, !taken.contains((cell.row + 1) * cols - 1) else { return cell }
            var wide = cell
            wide.cols = 3
            return wide
        })
    }
}

/// "month:2026-12-27/0": the tile shows a month (firmware/src/deck/deck_calendar.c).
public struct MonthDay: Equatable, Sendable {
    public var year: Int
    public var month: Int
    public var day: Int
    /// 0 = Monday: the column of the first of the month.
    public var lead: Int
    public var days: Int

    public init?(value: String) {
        guard let match = value.wholeMatch(of: /month:(\d{4})-(\d\d)-(\d\d)\/\d/),
              let year = Int(match.1), let month = Int(match.2), let day = Int(match.3), (1...12).contains(month)
        else { return nil }
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = .gmt
        guard let first = calendar.date(from: DateComponents(year: year, month: month, day: 1)),
              let days = calendar.range(of: .day, in: .month, for: first)?.count, (1...days).contains(day)
        else { return nil }
        (self.year, self.month, self.day, self.days) = (year, month, day, days)
        lead = (calendar.component(.weekday, from: first) + 5) % 7
    }
}
