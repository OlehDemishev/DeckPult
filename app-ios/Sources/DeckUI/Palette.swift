import SwiftUI

/// The deck's colours, as in editor/src/lib/geometry/colors.ts and firmware/src/ui/deck_theme.c.
struct Palette: Equatable {
    var light: Bool

    var ground: RGB { light ? 0xF2F2F6 : 0x000000 }
    var text: RGB { light ? 0x000000 : 0xFFFFFF }
    var muted: RGB { light ? 0x6C6C70 : 0x8E8E93 }
    var neutral: RGB { light ? 0xFFFFFF : 0x1F1F22 }
    var caption: RGB { light ? 0xC93400 : 0xFF9F0A }
    var today: RGB { light ? 0xE0281E : 0xFF453A }
    private var tintBase: RGB { light ? 0xFFFFFF : 0x0B0B0D }

    /// Colours of tiles without their own, by the tile's place in the page.
    private static let accents: [RGB] = [0x0A84FF, 0x40C8E0, 0xFF9F0A, 0xFF375F, 0xBF5AF2]

    struct Tile: Equatable {
        /// The tile's own colour, undimmed.
        var full: RGB
        var ground: RGB
        var accent: RGB
        var text: RGB
    }

    /// At rest a tint of the colour with the icon in the colour itself; switched on, filled with it.
    func tile(color own: UInt32, index: Int, on: Bool, neutral isNeutral: Bool) -> Tile {
        let full = own == 0 ? Self.accents[index % Self.accents.count] : RGB(value: own)
        if on {
            let text: RGB = full.brightness > 150 ? 0x000000 : 0xFFFFFF
            return Tile(full: full, ground: full, accent: text, text: text)
        }
        var accent = full
        for _ in 0..<4 {
            if light ? accent.brightness <= 150 : accent.brightness >= 90 { break }
            accent = light ? accent.mixed(0.85, over: 0x000000) : accent.mixed(0.75, over: 0xFFFFFF)
        }
        return Tile(full: full, ground: isNeutral && own == 0 ? neutral : full.mixed(light ? 0.24 : 0.21, over: tintBase), accent: accent, text: text)
    }
}

struct RGB: Equatable, ExpressibleByIntegerLiteral {
    var value: UInt32
    init(value: UInt32) { self.value = value & 0xFFFFFF }
    init(integerLiteral value: UInt32) { self.init(value: value) }

    private var channels: [Double] { [16, 8, 0].map { Double((value >> $0) & 0xFF) } }
    /// Perceived, 0...255.
    var brightness: Double { zip(channels, [0.299, 0.587, 0.114]).reduce(0) { $0 + $1.0 * $1.1 } }

    func mixed(_ part: Double, over other: RGB) -> RGB {
        RGB(value: zip(channels, other.channels).reduce(0) { $0 << 8 | UInt32(($1.0 * part + $1.1 * (1 - part)).rounded()) })
    }

    var color: Color {
        let c = channels
        return Color(.sRGB, red: c[0] / 255, green: c[1] / 255, blue: c[2] / 255)
    }
}

/// The deck's built-in icons (`sym:<name>`, editor/src/lib/icons/symbols.ts) in Apple's symbols, which may be used on
/// Apple's devices only.
enum Symbols {
    static func name(_ iconId: String) -> String? {
        iconId.hasPrefix("sym:") ? names[String(iconId.dropFirst(4))] : nil
    }

    static let names: [String: String] = [
        "audio": "music.note", "bell": "bell.fill", "bluetooth": "dot.radiowaves.left.and.right", "call": "phone.fill",
        "camera": "camera.fill", "charge": "bolt.fill", "close": "xmark", "copy": "doc.on.doc.fill", "cut": "scissors",
        "directory": "folder.fill", "down": "chevron.down", "download": "square.and.arrow.down.fill", "edit": "pencil",
        "eject": "eject.fill", "envelope": "envelope.fill", "eye_close": "eye.slash.fill", "eye_open": "eye.fill",
        "file": "doc.fill", "gps": "location.fill", "home": "house.fill", "image": "photo.fill", "keyboard": "keyboard.fill",
        "left": "chevron.left", "lightbulb": "lightbulb.fill", "list": "list.bullet", "loop": "repeat",
        "microphone": "mic.fill", "microphone_off": "mic.slash.fill", "minus": "minus", "mute": "speaker.slash.fill",
        "next": "forward.end.fill", "ok": "checkmark", "paste": "clipboard.fill", "pause": "pause.fill", "play": "play.fill",
        "plus": "plus", "power": "power", "prev": "backward.end.fill", "refresh": "arrow.clockwise", "right": "chevron.right",
        "save": "square.and.arrow.down.on.square.fill", "settings": "gearshape.fill", "shuffle": "shuffle", "stop": "stop.fill",
        "trash": "trash.fill", "up": "chevron.up", "upload": "square.and.arrow.up.fill", "usb": "cable.connector",
        "video": "video.fill", "volume_max": "speaker.wave.3.fill", "volume_mid": "speaker.wave.1.fill",
        "warning": "exclamationmark.triangle.fill", "wifi": "wifi",
    ]
}
