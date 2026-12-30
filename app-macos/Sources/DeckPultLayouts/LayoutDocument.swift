import DeckPultLink
import DeckPultProtocol
import Foundation
import SwiftProtobuf

/// Why a layout document was refused (bridge error `invalid_layout`). `detail` is English, for logs: it names ids and
/// numbers, never labels or the text of actions.
public struct LayoutError: Error, Sendable, Equatable, CustomStringConvertible {
    public var detail: String
    public init(_ detail: String) { self.detail = detail }
    public var description: String { detail }
}

/// One deck's layout as the editor and the files see it (docs/EDITOR.md, "Layout document"). `pages` are protocol
/// messages, read and written in the canonical proto3 JSON form by SwiftProtobuf, never by hand.
public struct LayoutDocument: Sendable, Equatable {
    public static let format = 1
    /// The firmware's first-boot layout; a document never keeps it as its id.
    public static let defaultLayoutId = "default"

    /// A UUID; empty while the app has not assigned one.
    public var layoutId: String
    public var revision: UInt32
    public var startPageId: String
    /// How far the deck is turned clockwise from its native position: 0, 90, 180 or 270.
    public var rotation: UInt32
    /// Abstract background wallpaper id (e.g. `wp:aurora`), or empty for the solid dark background.
    public var wallpaper: String
    /// Page-switch animation style.
    public var transition: DPPageTransition
    public var pages: [DPPage]

    public init(layoutId: String = "", revision: UInt32 = 0, startPageId: String = "", rotation: UInt32 = 0,
                wallpaper: String = "", transition: DPPageTransition = .unspecified, pages: [DPPage]) {
        self.layoutId = layoutId
        self.revision = revision
        self.startPageId = startPageId
        self.rotation = rotation
        self.wallpaper = wallpaper
        self.transition = transition
        self.pages = Self.withSpans(pages)
    }

    /// A tile without a span takes one cell, as the deck and the editor show it. Everything that reads pages (files, the
    /// editor, the deck) comes through here, so a layout that shows well can always be saved again.
    private static func withSpans(_ pages: [DPPage]) -> [DPPage] {
        pages.map { page in
            guard page.tiles.contains(where: { $0.colSpan == 0 || $0.rowSpan == 0 }) else { return page }
            var page = page
            for index in page.tiles.indices {
                if page.tiles[index].colSpan == 0 { page.tiles[index].colSpan = 1 }
                if page.tiles[index].rowSpan == 0 { page.tiles[index].rowSpan = 1 }
            }
            return page
        }
    }

    // MARK: - JSON

    private static let keys: Set<String> = [
        "format", "layoutId", "revision", "startPageId", "rotation", "wallpaper", "transition", "pages",
    ]

    /// Reads a document. Unknown keys, an unknown `format` and pages that are not valid `Page` JSON are refused.
    /// Limits are checked separately by `validate()`.
    public init(json: JSONValue) throws(LayoutError) {
        guard let object = json.objectValue else { throw LayoutError("not an object") }
        if let unknown = object.keys.first(where: { !Self.keys.contains($0) }) {
            throw LayoutError("unknown key \(unknown.prefix(40))")
        }
        guard let format = object["format"]?.integer(Int.self) else { throw LayoutError("format missing") }
        guard format == Self.format else { throw LayoutError("unknown format \(format)") }

        switch object["layoutId"] {
        case nil, .null: layoutId = ""
        case .string(let id): layoutId = id
        default: throw LayoutError("layoutId is not a string")
        }
        switch object["revision"] {
        case nil, .null: revision = 0
        case let value?:
            guard let number = value.integer(UInt32.self) else { throw LayoutError("revision is not a uint32") }
            revision = number
        }
        switch object["startPageId"] {
        case nil, .null: startPageId = ""
        case .string(let id): startPageId = id
        default: throw LayoutError("startPageId is not a string")
        }
        switch object["rotation"] {
        case nil, .null: rotation = 0
        case let value?:
            guard let number = value.integer(UInt32.self) else { throw LayoutError("rotation is not a uint32") }
            rotation = number
        }
        switch object["wallpaper"] {
        case nil, .null: wallpaper = ""
        case .string(let id): wallpaper = id
        default: throw LayoutError("wallpaper is not a string")
        }
        switch object["transition"] {
        case nil, .null: transition = .unspecified
        case .string(let name):
            guard let parsed = Self.parseTransition(name) else { throw LayoutError("bad transition") }
            transition = parsed
        case let value?:
            guard let raw = value.integer(Int.self), (0...4).contains(raw),
                  let parsed = DPPageTransition(rawValue: raw)
            else { throw LayoutError("bad transition") }
            transition = parsed
        }
        guard case .array(let list)? = object["pages"] else { throw LayoutError("pages missing") }
        guard list.count <= Limits.maxPages else { throw LayoutError("more than \(Limits.maxPages) pages") }
        var pages: [DPPage] = []
        for (index, element) in list.enumerated() {
            guard case .object = element else { throw LayoutError("page \(index) is not an object") }
            do {
                pages.append(try DPPage(jsonUTF8Data: element.encoded()))
            } catch {
                throw LayoutError("page \(index) is not a valid Page")
            }
        }
        self.pages = Self.withSpans(pages)
    }

    /// The document as JSON, pages in canonical proto3 JSON.
    public func json() -> JSONValue {
        let pages = pages.map { page -> JSONValue in
            // Serialising a valid message cannot fail; the result is JSON that JSONValue reads back.
            guard let data = try? page.jsonUTF8Data(), let value = try? JSONValue.parse(data) else { return [:] }
            return value
        }
        return [
            "format": .number(Double(Self.format)),
            "layoutId": .string(layoutId),
            "revision": .number(Double(revision)),
            "startPageId": .string(startPageId),
            "rotation": .number(Double(rotation)),
            "wallpaper": .string(wallpaper),
            "transition": .string(Self.transitionName(transition)),
            "pages": .array(pages),
        ]
    }

    private static func parseTransition(_ name: String) -> DPPageTransition? {
        switch name {
        case "", "PAGE_TRANSITION_UNSPECIFIED": DPPageTransition.unspecified
        case "PAGE_TRANSITION_SLIDE": DPPageTransition.slide
        case "PAGE_TRANSITION_FADE": DPPageTransition.fade
        case "PAGE_TRANSITION_ZOOM": DPPageTransition.zoom
        case "PAGE_TRANSITION_NONE": DPPageTransition.none
        default: nil
        }
    }

    private static func transitionName(_ value: DPPageTransition) -> String {
        switch value {
        case .unspecified: "PAGE_TRANSITION_UNSPECIFIED"
        case .slide: "PAGE_TRANSITION_SLIDE"
        case .fade: "PAGE_TRANSITION_FADE"
        case .zoom: "PAGE_TRANSITION_ZOOM"
        case .none: "PAGE_TRANSITION_NONE"
        case .UNRECOGNIZED: "PAGE_TRANSITION_UNSPECIFIED"
        }
    }

    /// Same pages, start page, rotation, wallpaper and transition (what the user edits; id and revision belong to the app).
    public func hasSameContent(as other: LayoutDocument) -> Bool {
        startPageId == other.startPageId && rotation == other.rotation
            && wallpaper == other.wallpaper && transition == other.transition && pages == other.pages
    }

    // MARK: - Limits

    public enum Limits {
        public static let maxPages = 32
        public static let maxTilesPerPage = 64
        public static let maxIdBytes = 23
        public static let maxTextBytes = 47
        public static let maxGrid: UInt32 = 8
        /// Longest `layout_id` a deck can store (proto/deckpult.options).
        public static let maxLayoutIdBytes = 39
    }

    /// `A-Z a-z 0-9 _ -`, 1 to 23 bytes: page and tile ids (docs/EDITOR.md).
    public static func isValidId(_ id: String) -> Bool {
        let bytes = Array(id.utf8)
        guard (1...Limits.maxIdBytes).contains(bytes.count) else { return false }
        return bytes.allSatisfy {
            (0x30...0x39).contains($0) || (0x41...0x5A).contains($0) || (0x61...0x7A).contains($0)
                || $0 == UInt8(ascii: "_") || $0 == UInt8(ascii: "-")
        }
    }

    /// Checks every limit of docs/EDITOR.md ("Layout document").
    public func validate() throws(LayoutError) {
        guard (1...Limits.maxPages).contains(pages.count) else { throw LayoutError("\(pages.count) pages") }
        guard layoutId.utf8.count <= Limits.maxLayoutIdBytes else { throw LayoutError("layoutId too long") }
        guard [0, 90, 180, 270].contains(rotation) else { throw LayoutError("rotation \(rotation)") }
        guard wallpaper.utf8.count <= Limits.maxIdBytes else { throw LayoutError("wallpaper id too long") }
        if case .UNRECOGNIZED = transition { throw LayoutError("bad transition") }
        var pageIds = Set<String>()
        for (index, page) in pages.enumerated() {
            guard Self.isValidId(page.pageID) else { throw LayoutError("page \(index): bad page id") }
            guard pageIds.insert(page.pageID).inserted else { throw LayoutError("page \(index): duplicate page id") }
        }
        if !startPageId.isEmpty, !pageIds.contains(startPageId) { throw LayoutError("unknown start page") }

        for (index, page) in pages.enumerated() {
            let at = "page \(page.pageID)"
            guard page.name.utf8.count <= Limits.maxTextBytes else { throw LayoutError("\(at): name too long") }
            let gridKnown = page.cols != 0 || page.rows != 0
            if gridKnown {
                guard (1...Limits.maxGrid).contains(page.cols), (1...Limits.maxGrid).contains(page.rows) else {
                    throw LayoutError("\(at): grid \(page.cols)x\(page.rows)")
                }
            }
            // The deck chooses the grid when both are 0; tiles must still fit the largest one.
            let cols = gridKnown ? page.cols : Limits.maxGrid
            let rows = gridKnown ? page.rows : Limits.maxGrid
            guard page.tiles.count <= Limits.maxTilesPerPage else { throw LayoutError("\(at): \(page.tiles.count) tiles") }
            var tileIds = Set<String>()
            var cells = Set<UInt32>()
            for tile in page.tiles {
                guard Self.isValidId(tile.keyID) else { throw LayoutError("\(at): bad tile id") }
                let tileAt = "\(at), tile \(tile.keyID)"
                guard tileIds.insert(tile.keyID).inserted else { throw LayoutError("\(tileAt): duplicate tile id") }
                guard (1...2).contains(tile.colSpan), (1...2).contains(tile.rowSpan) else {
                    throw LayoutError("\(tileAt): span \(tile.colSpan)x\(tile.rowSpan)")
                }
                guard tile.col < cols, tile.row < rows, tile.col + tile.colSpan <= cols, tile.row + tile.rowSpan <= rows
                else { throw LayoutError("\(tileAt): outside the grid") }
                for col in tile.col..<(tile.col + tile.colSpan) {
                    for row in tile.row..<(tile.row + tile.rowSpan) {
                        guard cells.insert(row * 16 + col).inserted else { throw LayoutError("\(tileAt): overlaps") }
                    }
                }
                guard tile.label.utf8.count <= Limits.maxTextBytes, tile.toggleOn.label.utf8.count <= Limits.maxTextBytes
                else { throw LayoutError("\(tileAt): label too long") }
                guard tile.iconID.utf8.count <= Limits.maxIdBytes, tile.toggleOn.iconID.utf8.count <= Limits.maxIdBytes
                else { throw LayoutError("\(tileAt): icon id too long") }
                if tile.kind == .folder, !tile.targetPageID.isEmpty, !pageIds.contains(tile.targetPageID) {
                    throw LayoutError("\(tileAt): unknown folder target")
                }
            }
            var swipeDirs = Set<DPSwipeDirection>()
            for swipe in page.swipes {
                guard swipe.direction != .unspecified, swipeDirs.insert(swipe.direction).inserted else {
                    throw LayoutError("\(at): bad or duplicate swipe direction")
                }
                if swipe.action == .openPage {
                    guard !swipe.targetPageID.isEmpty, pageIds.contains(swipe.targetPageID) else {
                        throw LayoutError("\(at): unknown swipe target")
                    }
                }
            }
            // A LayoutPage envelope with the largest numbers must fit (docs/LINK.md, rule 5).
            let envelope = DPEnvelope.with {
                $0.seq = .max
                $0.ack = .max
                $0.layoutPage = .with {
                    $0.revision = .max
                    $0.index = UInt32(Limits.maxPages - 1)
                    $0.page = page
                }
            }
            guard let size = try? envelope.serializedBytes() as [UInt8], size.count <= LinkLimits.maxEnvelopeSize else {
                throw LayoutError("page \(index) too large for one message")
            }
        }
    }
}
