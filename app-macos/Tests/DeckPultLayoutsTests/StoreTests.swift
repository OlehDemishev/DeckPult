import DeckPultLayouts
import DeckPultProtocol
import Foundation
import Testing

@Suite struct IconFileTests {
    @Test func goldenGoodIconsAreAccepted() throws {
        #expect(goodIcons.count == 5)
        for (id, file) in goodIcons {
            #expect(IconFile.id(of: file) == id)
            #expect(throws: Never.self) { try IconFile.validate(file, id: id) }
        }
    }

    @Test func goldenBadIconsAreRefused() throws {
        let folder = repoRoot.appending(path: "tests/icons/bad")
        let names = try FileManager.default.contentsOfDirectory(atPath: folder.path)
        #expect(names.count >= 13)
        for name in names {
            let file = try Data(contentsOf: folder.appending(path: name))
            let id = String(name.prefix(22))
            #expect(throws: IconFile.Problem.self, "\(name)") { try IconFile.validate(file, id: id) }
        }
    }

    @Test func iconIds() {
        #expect(IconFile.isUploadedId("i-0123456789abcdef0123"))
        #expect(!IconFile.isUploadedId("i-0123456789ABCDEF0123"))
        #expect(!IconFile.isUploadedId("i-0123456789abcdef012"))
        #expect(!IconFile.isUploadedId("sym:play"))
        #expect(!IconFile.isUploadedId("i-../../../etc/passwd0"))
    }
}

@Suite struct LayoutValidationTests {
    func document(_ pages: [DPPage], start: String = "") -> LayoutDocument {
        LayoutDocument(layoutId: ourId, revision: 1, startPageId: start, pages: pages)
    }

    func refused(_ document: LayoutDocument) -> String? {
        do {
            try document.validate()
            return nil
        } catch {
            return error.detail
        }
    }

    @Test func aGoodLayoutPasses() throws {
        var big = tile("big", col: 1, row: 0)
        big.colSpan = 2
        big.rowSpan = 2
        var folder = tile("f", col: 0, row: 1)
        folder.kind = .folder
        folder.targetPageID = "two"
        let pages = [page("home", tiles: [tile("a"), big, folder]), page("two", tiles: [], cols: 0, rows: 0)]
        #expect(refused(document(pages, start: "two")) == nil)
    }

    @Test func rotationIsQuarterTurnsAndPartOfTheContent() throws {
        var turned = document([page("home")])
        turned.rotation = 90
        #expect(refused(turned) == nil)
        #expect(try LayoutDocument(json: turned.json()) == turned)
        #expect(!turned.hasSameContent(as: document([page("home")])))
        turned.rotation = 45
        #expect(refused(turned) != nil)
        #expect(throws: LayoutError.self) {
            try LayoutDocument(json: ["format": 1, "rotation": "90", "pages": []])
        }
    }

    @Test func limitsAreChecked() {
        #expect(refused(document([])) != nil)
        #expect(refused(document((0..<33).map { page("p\($0)") })) != nil)
        #expect(refused(document([page("bad id")])) != nil)
        #expect(refused(document([page(String(repeating: "a", count: 24))])) != nil)
        #expect(refused(document([page(String(repeating: "a", count: 23))])) == nil)
        #expect(refused(document([page("a"), page("a")])) != nil)
        #expect(refused(document([page("a")], start: "b")) != nil)
        #expect(refused(document([page("a", cols: 0, rows: 3)])) != nil)
        #expect(refused(document([page("a", cols: 9, rows: 3)])) != nil)
        var long = page("a")
        long.name = String(repeating: "ü", count: 24)  // 48 bytes
        #expect(refused(document([long])) != nil)
        // Tiles.
        #expect(refused(document([page("a", tiles: [tile("t"), tile("t", col: 1)])])) != nil)
        #expect(refused(document([page("a", tiles: [tile("t"), tile("u")])])) != nil, "overlap")
        #expect(refused(document([page("a", tiles: [tile("t", col: 3)])])) != nil, "outside the grid")
        var wide = tile("w", col: 2)
        wide.colSpan = 2
        #expect(refused(document([page("a", tiles: [wide])])) != nil)
        var zero = tile("z")
        zero.rowSpan = 0
        #expect(refused(document([page("a", tiles: [zero])])) == nil, "no span = one cell")
        zero.rowSpan = 3
        #expect(refused(document([page("a", tiles: [zero])])) != nil)
        #expect(refused(document([page("a", tiles: [tile("t", label: String(repeating: "x", count: 48))])])) != nil)
        var toggle = tile("t")
        toggle.toggleOn.label = String(repeating: "x", count: 48)
        #expect(refused(document([page("a", tiles: [toggle])])) != nil)
        var folder = tile("f")
        folder.kind = .folder
        folder.targetPageID = "nowhere"
        #expect(refused(document([page("a", tiles: [folder])])) != nil)
        let many = (0..<65).map { tile("t\($0)", col: UInt32($0 % 8), row: UInt32($0 / 8)) }
        #expect(refused(document([page("a", tiles: many, cols: 8, rows: 8)])) != nil)
    }

    @Test func tilesWithoutSpansTakeOneCell() throws {
        // Written by hand or by a script: proto3 JSON leaves out zeros, and this blocked every later save of the deck.
        let json: JSONValue = ["format": 1, "layoutId": "x", "startPageId": "a", "pages": [
            ["pageId": "a", "cols": 3, "rows": 2, "tiles": [["keyId": "t", "kind": "TILE_KIND_HID"], ["keyId": "u", "col": 1, "colSpan": 2]]],
        ]]
        let document = try LayoutDocument(json: json)
        #expect(refused(document) == nil)
        #expect(document.pages[0].tiles.map(\.colSpan) == [1, 2])
        #expect(document.pages[0].tiles.map(\.rowSpan) == [1, 1])
    }

    @Test func aPageMustFitOneMessage() {
        var heavy = tile("t")
        heavy.hidActions = (0..<40).map { _ in .with { $0.text = String(repeating: "x", count: 1000) } }
        #expect(refused(document([page("a", tiles: [heavy])])) != nil)
    }

    @Test func jsonRoundTripAndStrictReading() throws {
        let original = document([page("home", tiles: [tile("a", icon: "sym:play", label: "Play")])], start: "home")
        let json = original.json()
        #expect(try LayoutDocument(json: json) == original)
        // Canonical proto3 JSON: enum names, camelCase fields.
        #expect(json.text().contains("\"TILE_KIND_HID\""))
        #expect(json.text().contains("\"keyId\":\"a\""))

        let unknownFormat: JSONValue = ["format": 2, "pages": []]
        #expect(throws: LayoutError("unknown format 2")) { try LayoutDocument(json: unknownFormat) }
        let unknownKey: JSONValue = ["format": 1, "pages": [], "extra": true]
        #expect(throws: LayoutError.self) { try LayoutDocument(json: unknownKey) }
        let badPage: JSONValue = ["format": 1, "pages": [["pageId": "a", "nope": 1]]]
        #expect(throws: LayoutError.self) { try LayoutDocument(json: badPage) }
        let badRevision: JSONValue = ["format": 1, "revision": -1, "pages": []]
        #expect(throws: LayoutError.self) { try LayoutDocument(json: badRevision) }
        let boolFormat: JSONValue = ["format": true, "pages": []]
        #expect(throws: LayoutError.self) { try LayoutDocument(json: boolFormat) }
    }

    @Test func wallpaperAndTransitionRoundTripAndValidation() throws {
        for transition in DPPageTransition.allCases {
            let doc = LayoutDocument(layoutId: ourId, revision: 1, startPageId: "home", rotation: 90,
                                     wallpaper: "wp:aurora", transition: transition, pages: [page("home")])
            try doc.validate()
            let decoded = try LayoutDocument(json: doc.json())
            #expect(decoded == doc)
            #expect(decoded.transition == transition)
            #expect(decoded.wallpaper == "wp:aurora")
        }
        let tooLong = LayoutDocument(layoutId: ourId, wallpaper: String(repeating: "a", count: 24), pages: [page("home")])
        #expect(throws: LayoutError.self) { try tooLong.validate() }
        let badTransition: JSONValue = ["format": 1, "transition": "PAGE_TRANSITION_UNKNOWN", "pages": []]
        #expect(throws: LayoutError.self) { try LayoutDocument(json: badTransition) }
    }
}

@Suite struct DocumentStoreTests {
    let folder = scratchFolder()
    let store: DocumentStore

    init() { store = DocumentStore(root: folder) }

    var decksFolder: URL { folder.appending(path: "decks") }
    func files(_ sub: String) -> [String] {
        ((try? FileManager.default.contentsOfDirectory(atPath: folder.appending(path: sub).path)) ?? []).sorted()
    }

    @Test func recordsRoundTripAndWritesLeaveNoTemporaryFiles() throws {
        var record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", name: "Studio",
                                hello: .with { $0.deviceID = "dp-a1b2c3d4e5f6"; $0.width = 480; $0.boardID = "x" },
                                layout: LayoutDocument(layoutId: ourId, revision: 3, pages: twoPages()),
                                syncedRevision: 3, edited: true, sendRequested: false)
        try store.save(record)
        record.name = nil
        try store.save(record)
        #expect(store.loadDecks() == ["dp-a1b2c3d4e5f6": record])
        #expect(files("decks") == ["dp-a1b2c3d4e5f6.json"])
    }

    @Test func unreadableFilesAreRenamedAndNeverOverwritten() throws {
        try store.save(DeckRecord(deviceId: "dp-000000000001"))
        try FileManager.default.createDirectory(at: decksFolder, withIntermediateDirectories: true)
        try Data("{ not json".utf8).write(to: decksFolder.appending(path: "dp-a1b2c3d4e5f6.json"))
        try Data(#"{"format":1,"deviceId":"dp-ffffffffffff","layout":null,"syncedRevision":0,"edited":false,"sendRequested":false}"#.utf8)
            .write(to: decksFolder.appending(path: "dp-a1b2c3d4e5f7.json"))
        try Data(#"{"format":9}"#.utf8).write(to: decksFolder.appending(path: "dp-a1b2c3d4e5f8.json"))
        try Data("left alone".utf8).write(to: decksFolder.appending(path: "notes.txt"))

        let loaded = store.loadDecks()
        #expect(Set(loaded.keys) == ["dp-000000000001"])
        #expect(files("decks") == [
            "dp-000000000001.json", "dp-a1b2c3d4e5f6.json.bad", "dp-a1b2c3d4e5f7.json.bad", "dp-a1b2c3d4e5f8.json.bad",
            "notes.txt",
        ])
        // The same name breaks again: the first .bad file stays.
        try Data("again".utf8).write(to: decksFolder.appending(path: "dp-a1b2c3d4e5f6.json"))
        _ = store.loadDecks()
        #expect(files("decks").contains("dp-a1b2c3d4e5f6.json.2.bad"))
        #expect(try String(contentsOf: decksFolder.appending(path: "dp-a1b2c3d4e5f6.json.bad"), encoding: .utf8) == "{ not json")
    }

    @Test func idsAreCheckedBeforeTheyBecomePaths() throws {
        #expect(throws: DocumentStore.StoreError.badId) { try store.save(DeckRecord(deviceId: "../../escape")) }
        #expect(throws: DocumentStore.StoreError.badId) { try store.deleteDeck("dp-a1b2c3d4e5f6/../x") }
        #expect(store.icon("../decks/dp-a1b2c3d4e5f6") == nil)
        #expect(files("decks").isEmpty)
    }

    @Test func iconsAreStoredOnceCheckedOnReadAndCollected() throws {
        let id = try store.putIcon(smallIcon.value)
        #expect(id == smallIcon.key)
        #expect(try store.putIcon(smallIcon.value) == id)
        #expect(store.icon(id) == smallIcon.value)
        _ = try store.putIcon(bigIcon.value)

        // A damaged file is renamed, not served.
        try Data([1, 2, 3]).write(to: folder.appending(path: "icons/\(bigIcon.key).dpi"))
        #expect(store.icon(bigIcon.key) == nil)
        #expect(files("icons").contains("\(bigIcon.key).dpi.bad"))

        _ = try store.putIcon(bigIcon.value)
        store.deleteIcons(notIn: [bigIcon.key])
        #expect(store.storedIconIds() == [bigIcon.key])
    }

    @MainActor
    @Test func unusedIconsAreDeletedAtStart() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6",
                                layout: LayoutDocument(layoutId: ourId, pages: twoPages(icons: [smallIcon.key])))
        let rig = Rig(records: [record], icons: [smallIcon.value, bigIcon.value])
        #expect(rig.store.storedIconIds() == [smallIcon.key])
        // Temporary files of an interrupted write are removed too.
        try Data().write(to: rig.folder.appending(path: "decks/.dp-a1b2c3d4e5f6.json.123.tmp"))
        rig.store.removeTemporaryFiles()
        #expect(!((try? FileManager.default.contentsOfDirectory(atPath: rig.folder.appending(path: "decks").path)) ?? [])
            .contains { $0.hasSuffix(".tmp") })
    }
}
