import DeckPultLayouts
import DeckPultProtocol
import Testing

/// docs/EDITOR.md, "Keeping computer and deck in step": one test per row of the table.
@Suite struct DecisionTableTests {
    static let ours = "0b0c6c7e-6f0e-4a6e-9a6b-0f6f2a1f4d55"
    static let theirs = "9e3a1c55-0d1f-4c4b-8f5e-2a6b7c8d9e0f"

    func deck(_ id: String, revision: UInt32 = 3, pages: UInt32 = 2) -> DPLayoutState {
        .with {
            $0.layoutID = id
            $0.revision = revision
            $0.pageCount = pages
        }
    }

    func record(synced: UInt32 = 0, edited: Bool = false, requested: Bool = false, layoutId: String = ours) -> DeckRecord {
        DeckRecord(deviceId: "dp-a1b2c3d4e5f6",
                   layout: LayoutDocument(layoutId: layoutId, revision: synced, pages: [page("home")]),
                   syncedRevision: synced, edited: edited, sendRequested: requested)
    }

    func decide(_ deck: DPLayoutState, _ record: DeckRecord?) -> LayoutSync.Decision {
        LayoutSync.decide(deck: deck, record: record)
    }

    @Test func anyLayoutWithPagesAndNoDocumentIsPulled() {
        #expect(decide(deck(Self.theirs), nil) == .pull)
        #expect(decide(deck("default", revision: 0, pages: 1), nil) == .pull)
        #expect(decide(deck("default", revision: 0, pages: 1), DeckRecord(deviceId: "dp-a1b2c3d4e5f6")) == .pull)
        // Nothing to read.
        #expect(decide(deck("", revision: 0, pages: 0), nil) == .nothing)
    }

    @Test func defaultOrEmptyDeckWithNeverSentDocumentIsADraft() {
        #expect(decide(deck("default", pages: 1), record()) == .nothing)
        #expect(decide(deck("", revision: 0, pages: 0), record(edited: true)) == .nothing)
    }

    @Test func defaultOrEmptyDeckWithSentOrRequestedDocumentGetsItAgain() {
        #expect(decide(deck("default", pages: 1), record(synced: 4)) == .send)
        #expect(decide(deck("", revision: 0, pages: 0), record(synced: 4)) == .send)
        #expect(decide(deck("default", pages: 1), record(requested: true)) == .send)
    }

    @Test func sameRevisionNotRequestedDoesNothing() {
        #expect(decide(deck(Self.ours, revision: 4), record(synced: 4)) == .nothing)
        #expect(decide(deck(Self.ours, revision: 4), record(synced: 4, edited: true)) == .nothing)
    }

    @Test func sameRevisionRequestedSends() {
        #expect(decide(deck(Self.ours, revision: 4), record(synced: 4, requested: true)) == .send)
        #expect(decide(deck(Self.ours, revision: 4), record(synced: 4, edited: true, requested: true)) == .send)
    }

    @Test func otherRevisionNotEditedIsPulled() {
        #expect(decide(deck(Self.ours, revision: 7), record(synced: 4)) == .pull)
        #expect(decide(deck(Self.ours, revision: 7), record(synced: 4, requested: true)) == .pull)
    }

    @Test func otherRevisionEditedIsAConflict() {
        #expect(decide(deck(Self.ours, revision: 7), record(synced: 4, edited: true)) == .conflict)
    }

    @Test func anotherLayoutAndANeverSentUneditedDocumentIsPulled() {
        #expect(decide(deck(Self.theirs), record()) == .pull)
    }

    @Test func anotherLayoutAndASentOrEditedDocumentIsAConflict() {
        #expect(decide(deck(Self.theirs), record(synced: 2)) == .conflict)
        #expect(decide(deck(Self.theirs), record(edited: true)) == .conflict)
        // A send the user asked for counts like an edit: it is never dropped by a pull.
        #expect(decide(deck(Self.theirs), record(requested: true)) == .conflict)
    }
}
