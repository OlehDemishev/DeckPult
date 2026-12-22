import CryptoKit
import Foundation

/// An update file (docs/FIRMWARE-UPDATE.md, "Update file"): 192 bytes of signed header, then the image. The deck checks the
/// signature; here only what tells a whole file from a broken one.
public struct FirmwareFile: Sendable, Equatable {
    public struct Header: Sendable, Equatable {
        public static let size = 192
        public var bytes: Data
        public var boardId: String
        public var version: String
        public var imageSize: Int
        var sha256: Data

        public init?(_ data: Data) {
            guard data.count >= Self.size else { return nil }
            bytes = Data(data.prefix(Self.size))
            let raw = [UInt8](bytes)
            func number(_ at: Int) -> Int { (0..<4).reduce(0) { $0 | Int(raw[at + $1]) << (8 * $1) } }
            func text(_ range: Range<Int>) -> String { String(decoding: raw[range].prefix { $0 != 0 }, as: UTF8.self) }
            guard raw.starts(with: Array("DPFW".utf8)), number(4) == 1 else { return nil }
            imageSize = number(8)
            boardId = text(12..<60)
            version = text(60..<84)
            sha256 = Data(raw[84..<116])
            guard imageSize > 0, !boardId.isEmpty, FirmwareVersion(version) != nil else { return nil }
        }
    }

    public let header: Header
    public let image: Data

    public init?(_ data: Data) {
        guard let header = Header(data) else { return nil }
        let image = Data(data.dropFirst(Header.size))
        guard image.count == header.imageSize, Data(SHA256.hash(data: image)) == header.sha256 else { return nil }
        self.header = header
        self.image = image
    }
}

/// "1.2.3" or "1.2.3-anything", compared without the suffix, exactly as the deck does (firmware/src/update/fw_update.c).
public struct FirmwareVersion: Sendable, Comparable {
    let numbers: [Int]

    public init?(_ text: String) {
        let parts = text.prefix { $0 != "-" }.split(separator: ".", omittingEmptySubsequences: false)
        numbers = parts.compactMap { part in
            (1...5).contains(part.utf8.count) && part.utf8.allSatisfy { (0x30...0x39).contains($0) } ? Int(part) : nil
        }
        guard parts.count == 3, numbers.count == 3 else { return nil }
    }

    public static func < (a: Self, b: Self) -> Bool { a.numbers.lexicographicallyPrecedes(b.numbers) }
}

/// The update files that came with the app, one per board.
public struct FirmwareLibrary: Sendable {
    public struct Entry: Sendable, Equatable {
        public var version: String
        var url: URL
    }

    let entries: [String: Entry]

    /// Reads the headers in `folder`. No folder, no updates: a build without firmware is fine.
    public init(folder: URL?) {
        var entries: [String: Entry] = [:]
        let files = folder.flatMap { try? FileManager.default.contentsOfDirectory(at: $0, includingPropertiesForKeys: nil) } ?? []
        for url in files where url.pathExtension == "dpfw" {
            guard let handle = try? FileHandle(forReadingFrom: url) else { continue }
            defer { try? handle.close() }
            guard let data = try? handle.read(upToCount: FirmwareFile.Header.size), let header = FirmwareFile.Header(data) else { continue }
            entries[header.boardId] = Entry(version: header.version, url: url)
        }
        self.entries = entries
    }

    public var boards: [String] { entries.keys.sorted() }

    func file(for boardId: String) -> FirmwareFile? {
        entries[boardId].flatMap { try? Data(contentsOf: $0.url) }.flatMap(FirmwareFile.init)
    }
}
