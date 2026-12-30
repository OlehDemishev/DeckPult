import SwiftUI

/// Sizes and places on this screen, in points. An iPad looks like the large deck, with a strip on either side; an upright
/// device has its controls below the tiles, where the thumb is.
struct Metrics: Equatable {
    var size: CGSize
    var phone: Bool
    var upright: Bool
    /// Around the tiles.
    var grid: CGRect
    var header: CGRect
    var gap: CGFloat
    /// Width of a strip and size of its round keys.
    var strip: CGFloat
    var title: CGFloat
    var volume: CGRect
    var home: CGRect
    var colors: CGRect
    /// Turns the screen dark. Not on an upright device: there it would cost the volume its room.
    var sleep: CGRect?

    init(size: CGSize, safe: EdgeInsets) {
        self.size = size
        phone = min(size.width, size.height) < 480
        upright = size.height > size.width
        gap = phone ? (upright ? 12 : 10) : 15
        strip = phone ? (upright ? 64 : 58) : 78
        title = phone ? (upright ? 26 : 21) : 27
        let side = max(phone ? 18 : 20, max(safe.leading, safe.trailing))
        let barTop = phone && upright ? max(safe.top, 14) : max(0, safe.top - 12)
        let barHeight: CGFloat = phone ? (upright ? 48 : 46) : 62
        let top = barTop + barHeight
        let bottom = max(phone ? 16 : 20, safe.bottom - (upright ? 2 : 0))
        let width = size.width - 2 * side
        if upright {
            let y = size.height - bottom - strip
            grid = CGRect(x: side, y: top, width: width, height: max(1, y - gap - top))
            home = CGRect(x: side, y: y, width: strip, height: strip)
            colors = CGRect(x: side + width - strip, y: y, width: strip, height: strip)
            volume = CGRect(x: home.maxX + gap, y: y, width: max(1, width - 2 * (strip + gap)), height: strip)
        } else {
            let height = max(1, size.height - top - bottom)
            grid = CGRect(x: side + strip + gap, y: top, width: max(1, width - 2 * (strip + gap)), height: height)
            volume = CGRect(x: side, y: top, width: strip, height: height)
            let x = side + width - strip
            home = CGRect(x: x, y: top, width: strip, height: strip)
            colors = CGRect(x: x, y: top + (height - strip) / 2, width: strip, height: strip)
            sleep = CGRect(x: x, y: top + height - strip, width: strip, height: strip)
        }
        header = CGRect(x: grid.minX, y: barTop, width: grid.width, height: barHeight)
    }

    /// The place of cells in a grid of `cols` x `rows`.
    func frame(col: Int, row: Int, cols: Int, rows: Int, of grid: (cols: Int, rows: Int)) -> CGRect {
        let cell = cell(cols: grid.cols, rows: grid.rows)
        return CGRect(x: self.grid.minX + CGFloat(col) * (cell.width + gap), y: self.grid.minY + CGFloat(row) * (cell.height + gap),
                      width: CGFloat(cols) * (cell.width + gap) - gap, height: CGFloat(rows) * (cell.height + gap) - gap)
    }

    func cell(cols: Int, rows: Int) -> CGSize {
        CGSize(width: (grid.width - gap * CGFloat(cols - 1)) / CGFloat(cols), height: (grid.height - gap * CGFloat(rows - 1)) / CGFloat(rows))
    }
}
