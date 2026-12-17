import CryptoKit
import DeckPultProtocol
import Foundation

/// Icon files and their ids (docs/EDITOR.md, "Icons").
public enum IconFile {
    /// Bytes of one `IconChunk`.
    public static let chunkSize = 4096
    static let headerSize = 12
    static let maxSide = 128
    static let maxColors = 256
    /// The longest valid icon file: 256 colours, 128 x 128 pixels.
    public static let maxSize = headerSize + 4 * maxColors + maxSide * maxSide

    public enum Problem: Error, Sendable, Equatable {
        case tooShort, magic, size, colors, reserved, length, palette
        /// The file is fine, but its content does not fit the id it came with.
        case wrongId
    }

    /// "i-" and the first 10 bytes of the file's SHA-256 in lower-case hex.
    public static func id(of file: Data) -> String {
        "i-" + SHA256.hash(data: file).prefix(10).map { String(format: "%02x", $0) }.joined()
    }

    /// `i-` and 20 lower-case hex digits: an uploaded icon. Safe to use as a file name.
    public static func isUploadedId(_ id: String) -> Bool {
        let bytes = Array(id.utf8)
        guard bytes.count == 22, bytes[0] == UInt8(ascii: "i"), bytes[1] == UInt8(ascii: "-") else { return false }
        return bytes.dropFirst(2).allSatisfy { (0x30...0x39).contains($0) || (0x61...0x66).contains($0) }
    }

    /// Checks the format (and, with `id`, that the content fits it).
    public static func validate(_ file: Data, id: String? = nil) throws(Problem) {
        let bytes = [UInt8](file)
        guard bytes.count >= headerSize else { throw .tooShort }
        guard bytes[0..<4] == [0x44, 0x50, 0x49, 0x31] else { throw .magic }  // "DPI1"
        func u16(_ at: Int) -> Int { Int(bytes[at]) | Int(bytes[at + 1]) << 8 }
        let width = u16(4), height = u16(6), colors = u16(8)
        guard (1...maxSide).contains(width), (1...maxSide).contains(height) else { throw .size }
        guard (1...maxColors).contains(colors) else { throw .colors }
        guard u16(10) == 0 else { throw .reserved }
        let pixels = headerSize + 4 * colors
        guard bytes.count == pixels + width * height else { throw .length }
        guard bytes[pixels...].allSatisfy({ Int($0) < colors }) else { throw .palette }
        if let id, Self.id(of: file) != id { throw .wrongId }
    }

    /// Uploaded icon ids a page uses (tiles and their "on" state), in order of first use, without duplicates.
    public static func uploadedIds(in pages: some Sequence<DPPage>) -> [String] {
        var seen = Set<String>()
        var result: [String] = []
        for page in pages {
            for tile in page.tiles {
                for id in [tile.iconID, tile.toggleOn.iconID] where isUploadedId(id) && seen.insert(id).inserted {
                    result.append(id)
                }
            }
        }
        return result
    }
}
