import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import Foundation
import Testing

/// The engine with the real registry and a fake deck that speaks the protocol.
@MainActor
final class Rig {
    let registry = DeviceRegistry(identity: testIdentity)
    let folder = scratchFolder()
    let store: DocumentStore
    let sync: LayoutSync
    var events: [LayoutEvent] = []
    let deviceId = "dp-a1b2c3d4e5f6"

    init(timings: SyncTimings = .standard, records: [DeckRecord] = [], icons: [Data] = []) {
        store = DocumentStore(root: folder)
        for record in records { try! store.save(record) }
        for icon in icons { _ = try! store.putIcon(icon) }
        sync = LayoutSync(store: store, registry: registry, timings: timings, defaultName: { "Deck \($0.suffix(4))" })
        sync.observe { [weak self] event in self?.events.append(event) }
        sync.start()
    }

    deinit {
        try? FileManager.default.removeItem(at: folder)
    }

    var status: SyncStatus { sync.status(deviceId) }
    var record: DeckRecord? { store.loadDecks()[deviceId] }

    func waitFor(_ state: SyncState, timeout: Duration = .seconds(30)) async -> Bool {
        await eventually(timeout: timeout) { self.status.state == state }
    }

    /// Waits until the engine knows the deck's layout and has nothing running.
    func settled(_ deck: FakeDeck) async -> Bool {
        await eventually {
            self.sync.deckLayoutState(self.deviceId) != nil && self.status.state != .sending && self.status.state != .pulling
        }
    }
}

let ourId = "0b0c6c7e-6f0e-4a6e-9a6b-0f6f2a1f4d55"
let theirId = "9e3a1c55-0d1f-4c4b-8f5e-2a6b7c8d9e0f"

func twoPages(icons: [String] = []) -> [DPPage] {
    let tiles = [tile("a", label: "Mail")] + icons.enumerated().map { tile("i\($0.offset)", col: UInt32($0.offset + 1), icon: $0.element) }
    return [page("home", tiles: tiles), page("two", tiles: [tile("b", icon: "sym:play")])]
}

@MainActor
@Suite(.timeLimit(.minutes(1))) struct SyncEngineTests {
    // MARK: - Rows of the decision table, end to end

    @Test func pullsTheDecksLayoutWithItsIconsWhenThereIsNoDocument() async throws {
        let rig = Rig()
        let deck = FakeDeck(layout: .init(layoutId: theirId, revision: 5, startPageId: "two", rotation: 270,
                                          pages: twoPages(icons: [bigIcon.key, smallIcon.key])),
                            icons: [bigIcon.key: bigIcon.value, smallIcon.key: smallIcon.value])
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.synced))
        let record = try #require(rig.record)
        #expect(record.layout?.layoutId == theirId)
        #expect(record.layout?.revision == 5)
        #expect(record.layout?.startPageId == "two")
        #expect(record.layout?.rotation == 270)
        #expect(record.layout?.pages == deck.layout?.pages)
        #expect(record.syncedRevision == 5)
        #expect(!record.edited)
        #expect(rig.store.icon(bigIcon.key) == bigIcon.value)
        #expect(rig.store.icon(smallIcon.key) == smallIcon.value)
        #expect(rig.events.contains { if case .layoutChanged(rig.deviceId, _) = $0 { true } else { false } })
        // The pull went page by page, then icon by icon, chunk by chunk.
        let requests = deck.received.compactMap { if case .layoutPageRequest(let r) = $0.body { r.index } else { nil } }
        #expect(requests == [0, 1])
        let iconRequests = deck.received.filter { if case .iconRequest = $0.body { true } else { false } }
        #expect(iconRequests.count == (bigIcon.value.count + 4095) / 4096 + 1)
    }

    @Test func pullFromTheDefaultLayoutGetsANewIdAndStaysADraft() async throws {
        let rig = Rig()
        let deck = FakeDeck(layout: .init(layoutId: "default", revision: 0, startPageId: "", pages: [page("home")]))
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.draft))
        let record = try #require(rig.record)
        let id = try #require(record.layout?.layoutId)
        #expect(UUID(uuidString: id) != nil)
        #expect(record.syncedRevision == 0)
        #expect(!record.edited)
        // Nothing is sent to a deck that still shows its first-boot layout.
        try await Task.sleep(for: .milliseconds(100))
        #expect(!deck.received.contains { if case .layoutBegin = $0.body { true } else { false } })
    }

    @Test func emptyDeckAndNoDocumentIsNone() async throws {
        let rig = Rig()
        let deck = FakeDeck()
        deck.connect(rig.registry)
        #expect(await eventually { rig.sync.deck(rig.deviceId)?.connected == true })
        try await Task.sleep(for: .milliseconds(100))
        #expect(rig.status == SyncStatus(.none))
        #expect(rig.sync.deck(rig.deviceId)?.name == "Deck e5f6")
        #expect(rig.record?.hello?.boardID == "lcdwiki-es3c35p")
    }

    @Test func neverSentDocumentAndDefaultDeckIsADraft() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, pages: twoPages()), edited: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck(layout: .init(layoutId: "default", revision: 0, startPageId: "", pages: [page("home")]))
        deck.connect(rig.registry)
        #expect(await rig.settled(deck))
        try await Task.sleep(for: .milliseconds(100))
        #expect(rig.status == SyncStatus(.draft))
        #expect(deck.layout?.layoutId == "default")
    }

    @Test func erasedDeckGetsTheDocumentAgainWithItsIcons() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6",
                                layout: LayoutDocument(layoutId: ourId, revision: 4, startPageId: "home", rotation: 90,
                                                       pages: twoPages(icons: [bigIcon.key, smallIcon.key])),
                                syncedRevision: 4)
        let rig = Rig(records: [record], icons: [bigIcon.value, smallIcon.value])
        let deck = FakeDeck()
        deck.connect(rig.registry)
        #expect(await eventually { deck.layout?.layoutId == ourId && deck.missingIcons().isEmpty })
        #expect(deck.layout?.revision == 5)
        #expect(deck.layout?.pages == record.layout?.pages)
        #expect(deck.layout?.startPageId == "home")
        #expect(deck.layout?.rotation == 90)
        #expect(await rig.waitFor(.synced))
        #expect(rig.record?.syncedRevision == 5)
        #expect(rig.record?.layout?.revision == 5)
        #expect(deck.icons[bigIcon.key] == bigIcon.value)
        // Rule 7: every large message is followed by a Ping before the next one.
        let bodies = deck.received.compactMap(\.body)
        for (index, body) in bodies.enumerated() {
            switch body {
            case .layoutPage, .iconChunk, .layoutBegin, .layoutCommit:
                guard case .ping = bodies[index + 1] else {
                    Issue.record("no Ping after \(body)")
                    continue
                }
            default: break
            }
        }
    }

    @Test func sameRevisionDoesNothingButUploadsMissingIcons() async throws {
        let pages = twoPages(icons: [smallIcon.key])
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 4, pages: pages),
                                syncedRevision: 4)
        let rig = Rig(records: [record], icons: [smallIcon.value])
        let deck = FakeDeck(layout: .init(layoutId: ourId, revision: 4, startPageId: "", pages: pages))
        deck.connect(rig.registry)
        #expect(await eventually { deck.icons[smallIcon.key] != nil })
        #expect(await rig.waitFor(.synced))
        #expect(!deck.received.contains { if case .layoutBegin = $0.body { true } else { false } })
    }

    @Test func requestedSendGoesOutWithTheNextRevision() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 4, pages: twoPages()),
                                syncedRevision: 4, edited: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck(layout: .init(layoutId: ourId, revision: 4, startPageId: "", pages: [page("home")]))
        deck.connect(rig.registry)
        #expect(await rig.settled(deck))
        #expect(rig.status == SyncStatus(.draft))

        try rig.sync.requestSend(for: rig.deviceId)
        #expect(await rig.waitFor(.synced))
        #expect(deck.layout?.revision == 5)
        #expect(deck.layout?.pages == record.layout?.pages)
        let stored = try #require(rig.record)
        #expect(!stored.sendRequested && !stored.edited && stored.syncedRevision == 5)
        // Progress was reported while sending.
        #expect(rig.events.contains { if case .syncChanged(_, let s) = $0 { s.state == .sending && s.progress != nil } else { false } })
    }

    @Test func revisionIsAboveBothSides() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 2, pages: twoPages()),
                                syncedRevision: 2, sendRequested: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck(layout: .init(layoutId: "", revision: 9, startPageId: "", pages: []))
        deck.connect(rig.registry)
        #expect(await eventually { deck.layout?.layoutId == ourId })
        #expect(deck.layout?.revision == 10)
    }

    @Test func otherRevisionWithoutEditsIsPulled() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 4, pages: twoPages()),
                                syncedRevision: 4)
        let rig = Rig(records: [record])
        let newer = [page("other")]
        let deck = FakeDeck(layout: .init(layoutId: ourId, revision: 6, startPageId: "", pages: newer))
        deck.connect(rig.registry)
        #expect(await eventually { rig.record?.syncedRevision == 6 })
        #expect(rig.record?.layout?.pages == newer)
        #expect(rig.status == SyncStatus(.synced))
    }

    @Test func otherRevisionWithEditsIsAConflictTheUserResolvesForTheComputer() async throws {
        let mine = twoPages()
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 4, pages: mine),
                                syncedRevision: 4, edited: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck(layout: .init(layoutId: ourId, revision: 6, startPageId: "", pages: [page("other")]))
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.conflict))
        #expect(throws: SyncError.busy("conflict: use layout.resolve")) { try rig.sync.requestSend(for: rig.deviceId) }

        try rig.sync.resolve(rig.deviceId, keep: .computer)
        #expect(await rig.waitFor(.synced))
        #expect(deck.layout?.pages == mine)
        #expect(deck.layout?.revision == 7)
    }

    @Test func conflictResolvedForTheDeckDropsTheEdits() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 4, pages: twoPages()),
                                syncedRevision: 4, edited: true)
        let rig = Rig(records: [record])
        let theirs = [page("other")]
        let deck = FakeDeck(layout: .init(layoutId: theirId, revision: 6, startPageId: "", pages: theirs))
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.conflict))
        try rig.sync.resolve(rig.deviceId, keep: .deck)
        #expect(await rig.waitFor(.synced))
        #expect(rig.record?.layout?.pages == theirs)
        #expect(rig.record?.layout?.layoutId == theirId)
        #expect(rig.record?.edited == false)
    }

    @Test func anotherLayoutAndANeverSentDocumentIsPulled() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, pages: twoPages()))
        let rig = Rig(records: [record])
        let deck = FakeDeck(layout: .init(layoutId: theirId, revision: 2, startPageId: "", pages: [page("x")]))
        deck.connect(rig.registry)
        #expect(await eventually { rig.record?.layout?.layoutId == theirId })
        #expect(await rig.waitFor(.synced))
    }

    @Test func anotherLayoutAndASentDocumentIsAConflict() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 3, pages: twoPages()),
                                syncedRevision: 3)
        let rig = Rig(records: [record])
        let deck = FakeDeck(layout: .init(layoutId: theirId, revision: 2, startPageId: "", pages: [page("x")]))
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.conflict))
        #expect(rig.record?.layout?.layoutId == ourId)
    }

    // MARK: - Failures and retries

    @Test func refusedPageFailsTheSendAndItIsRetriedAfterAReconnect() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 1, pages: twoPages()),
                                syncedRevision: 1, sendRequested: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck()
        deck.pageError = (1, .storageFull)
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.failed))
        #expect(rig.status.error == .storageFull)
        #expect(rig.record?.sendRequested == true)
        // Not in a loop: no second LayoutBegin while the link stays.
        try await Task.sleep(for: .milliseconds(200))
        #expect(deck.received.filter { if case .layoutBegin = $0.body { true } else { false } }.count == 1)
        // A save does not retry it either.
        var edited = try #require(rig.record?.layout)
        edited.pages[0].name = "Changed"
        try rig.sync.save(edited, for: rig.deviceId)
        try await Task.sleep(for: .milliseconds(100))
        #expect(deck.received.filter { if case .layoutBegin = $0.body { true } else { false } }.count == 1)

        deck.pageError = nil
        deck.disconnectAll()
        #expect(await eventually { rig.sync.deck(rig.deviceId)?.connected == false })
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.synced))
        #expect(deck.layout?.pages[0].name == "Changed")
    }

    @Test func otherErrorsAreRejected() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 1, pages: twoPages()),
                                syncedRevision: 1, sendRequested: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck()
        deck.pageError = (0, .badLayout)
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.failed))
        #expect(rig.status.error == .rejected)
        // The user can try again at once.
        deck.pageError = nil
        try rig.sync.requestSend(for: rig.deviceId)
        #expect(await rig.waitFor(.synced))
    }

    @Test func lostLinkFailsTheSendAndTheNextConnectionFinishesIt() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 1, pages: twoPages()),
                                syncedRevision: 1, sendRequested: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck()
        deck.intercept = { envelope, _ in
            if case .layoutPage(let page) = envelope.body, page.index == 1 {
                Task { @MainActor in deck.disconnectAll() }
                return false
            }
            return true
        }
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.failed))
        #expect(rig.status.error == .link)
        #expect(deck.layout == nil)
        #expect(rig.record?.sendRequested == true)

        deck.intercept = nil
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.synced))
        #expect(deck.layout?.layoutId == ourId)
    }

    @Test func notConnectedSendIsPendingUntilTheDeckComes() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, pages: twoPages()), edited: true)
        let rig = Rig(records: [record])
        try rig.sync.requestSend(for: rig.deviceId)
        #expect(rig.status == SyncStatus(.pending))
        let deck = FakeDeck(layout: .init(layoutId: "default", revision: 0, startPageId: "", pages: [page("home")]))
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.synced))
        #expect(deck.layout?.layoutId == ourId)
    }

    @Test func pullWithoutAnswerTimesOut() async throws {
        let rig = Rig(timings: SyncTimings(answerTimeout: .milliseconds(200)))
        let deck = FakeDeck(layout: .init(layoutId: theirId, revision: 2, startPageId: "", pages: [page("x")]))
        deck.ignoreRequests = true
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.failed))
        #expect(rig.status.error == .timeout)
        #expect(rig.record?.layout == nil)
    }

    @Test func pullRestartsWhenTheLayoutChangesMeanwhile() async throws {
        let rig = Rig()
        let deck = FakeDeck(layout: .init(layoutId: theirId, revision: 2, startPageId: "", pages: [page("x"), page("y")]))
        var changed = false
        deck.intercept = { envelope, _ in
            if case .layoutPageRequest(let request) = envelope.body, request.index == 1, !changed {
                // Another computer commits revision 3 just now.
                changed = true
                deck.layout = .init(layoutId: theirId, revision: 3, startPageId: "", pages: [page("z")])
                deck.announce()
            }
            return true
        }
        deck.connect(rig.registry)
        #expect(await eventually { rig.record?.syncedRevision == 3 })
        #expect(rig.record?.layout?.pages == [page("z")])
        #expect(await rig.waitFor(.synced))
    }

    // MARK: - Icons

    @Test func interruptedIconUploadFinishesAfterAReconnect() async throws {
        let pages = twoPages(icons: [bigIcon.key])
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 4, pages: pages),
                                syncedRevision: 4)
        let rig = Rig(records: [record], icons: [bigIcon.value])
        let deck = FakeDeck(layout: .init(layoutId: ourId, revision: 4, startPageId: "", pages: pages))
        var chunks = 0
        deck.intercept = { envelope, _ in
            if case .iconChunk = envelope.body {
                chunks += 1
                if chunks == 2 {
                    Task { @MainActor in deck.disconnectAll() }
                    return false
                }
            }
            return true
        }
        deck.connect(rig.registry)
        #expect(await eventually { chunks == 2 })
        #expect(await eventually { rig.sync.deck(rig.deviceId)?.connected == false })
        #expect(deck.icons.isEmpty)
        // Not an error for the user's work.
        #expect(rig.status == SyncStatus(.synced))

        deck.intercept = nil
        deck.connect(rig.registry)
        #expect(await eventually { deck.icons[bigIcon.key] == bigIcon.value })
    }

    @Test func refusedIconIsNotRetriedOnTheSameLink() async throws {
        let pages = twoPages(icons: [smallIcon.key, bigIcon.key])
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 4, pages: pages),
                                syncedRevision: 4)
        // This computer has only the small icon.
        let rig = Rig(records: [record], icons: [smallIcon.value])
        let deck = FakeDeck(layout: .init(layoutId: ourId, revision: 4, startPageId: "", pages: pages))
        deck.iconError = .storageFull
        deck.connect(rig.registry)
        #expect(await eventually { deck.received.contains { if case .iconChunk = $0.body { true } else { false } } })
        deck.announce()  // the deck says the same again
        try await Task.sleep(for: .milliseconds(200))
        #expect(deck.received.filter { if case .iconChunk = $0.body { true } else { false } }.count == 1)
        #expect(!deck.received.contains { if case .iconChunk(let c) = $0.body { c.iconID == bigIcon.key } else { false } })
        #expect(rig.status == SyncStatus(.synced))

        // A new link tries again.
        deck.iconError = nil
        deck.disconnectAll()
        #expect(await eventually { rig.sync.deck(rig.deviceId)?.connected == false })
        deck.connect(rig.registry)
        #expect(await eventually { deck.icons[smallIcon.key] != nil })
    }

    // MARK: - Edits during transfers

    @Test func editsSavedDuringASendStayEdited() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 1, pages: twoPages()),
                                syncedRevision: 1, edited: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck(layout: .init(layoutId: ourId, revision: 1, startPageId: "", pages: [page("home")]))
        deck.connect(rig.registry)
        #expect(await rig.settled(deck))
        deck.holding = true
        try rig.sync.requestSend(for: rig.deviceId)
        #expect(rig.status.state == .sending)
        var changed = try #require(rig.record?.layout)
        changed.pages[0].name = "During"
        let saved = try rig.sync.save(changed, for: rig.deviceId)
        #expect(saved.revision == 1)
        deck.release()
        #expect(await eventually { deck.layout?.revision == 2 })
        #expect(await rig.waitFor(.draft))
        let stored = try #require(rig.record)
        #expect(stored.edited)
        #expect(stored.syncedRevision == 2)
        #expect(stored.layout?.revision == 2)
        #expect(stored.layout?.pages[0].name == "During")
        #expect(deck.layout?.pages[0].name == "Home")
    }

    @Test func sendRequestedDuringASendIsNotLost() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 1, pages: twoPages()),
                                syncedRevision: 1, edited: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck(layout: .init(layoutId: ourId, revision: 1, startPageId: "", pages: [page("home")]))
        deck.connect(rig.registry)
        #expect(await rig.settled(deck))
        deck.holding = true
        try rig.sync.requestSend(for: rig.deviceId)
        var changed = try #require(rig.record?.layout)
        changed.pages[0].name = "Second"
        try rig.sync.save(changed, for: rig.deviceId)
        try rig.sync.requestSend(for: rig.deviceId)
        deck.release()
        #expect(await eventually { deck.layout?.revision == 3 })
        #expect(deck.layout?.pages[0].name == "Second")
        #expect(await rig.waitFor(.synced))
    }

    @Test func editsSavedDuringAPullMakeAConflict() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 1, pages: twoPages()),
                                syncedRevision: 1)
        let rig = Rig(records: [record])
        let deck = FakeDeck(layout: .init(layoutId: ourId, revision: 2, startPageId: "", pages: [page("x"), page("y")]))
        deck.intercept = { envelope, _ in
            if case .layoutPageRequest(let request) = envelope.body, request.index == 1 {
                var changed = rig.record!.layout!
                changed.pages[0].name = "Mine"
                _ = try? rig.sync.save(changed, for: rig.deviceId)
            }
            return true
        }
        deck.connect(rig.registry)
        #expect(await rig.waitFor(.conflict))
        #expect(rig.record?.layout?.pages[0].name == "Mine")
    }

    // MARK: - Links

    @Test func sendFailsWhenTheBestLinkChangesAndRestartsOnTheNewOne() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, revision: 1, pages: twoPages()),
                                syncedRevision: 1, sendRequested: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck()
        var plugged = false
        deck.intercept = { envelope, link in
            if case .layoutPage = envelope.body, link.channel.kind == .wifi, !plugged {
                // A cable is plugged in in the middle of the send over Wi-Fi.
                plugged = true
                Task { @MainActor in deck.connect(rig.registry, kind: .usb) }
            }
            return true
        }
        deck.connect(rig.registry, kind: .wifi)
        #expect(await eventually { deck.layout?.layoutId == ourId })
        #expect(await rig.waitFor(.synced))
        // The layout that took effect came over USB.
        let commits = deck.received.filter { if case .layoutCommit = $0.body { true } else { false } }
        #expect(commits.count >= 1)
        #expect(rig.sync.deck(rig.deviceId)?.link == .usb)
    }

    @Test func forgetIsRefusedWhileConnectedAndRenameWorks() async throws {
        let rig = Rig()
        let deck = FakeDeck()
        deck.connect(rig.registry)
        #expect(await eventually { rig.sync.deck(rig.deviceId)?.connected == true })
        #expect(throws: SyncError.busy("the deck is connected")) { try rig.sync.forget(rig.deviceId) }
        try rig.sync.rename(rig.deviceId, to: "  Studio  ")
        #expect(rig.sync.deck(rig.deviceId)?.name == "Studio")
        #expect(rig.record?.name == "Studio")
        try rig.sync.rename(rig.deviceId, to: "")
        #expect(rig.sync.deck(rig.deviceId)?.name == "Deck e5f6")

        deck.disconnectAll()
        #expect(await eventually { rig.sync.deck(rig.deviceId)?.connected == false })
        // Still known while away, with the data of its last Hello.
        #expect(rig.sync.deck(rig.deviceId)?.hello?.width == 480)
        try rig.sync.forget(rig.deviceId)
        #expect(rig.sync.deck(rig.deviceId) == nil)
        #expect(rig.record == nil)
    }

    @Test func saveAssignsTheIdAndKeepsTheRevision() async throws {
        let rig = Rig(records: [DeckRecord(deviceId: "dp-a1b2c3d4e5f6")])
        let first = try rig.sync.save(LayoutDocument(layoutId: "default", revision: 99, pages: twoPages()), for: rig.deviceId)
        #expect(UUID(uuidString: first.layoutId) != nil)
        #expect(first.revision == 0)
        var second = first
        second.layoutId = theirId
        second.revision = 50
        let stored = try rig.sync.save(second, for: rig.deviceId)
        #expect(stored.layoutId == first.layoutId)
        #expect(stored.revision == 0)
        #expect(throws: SyncError.notFound) { try rig.sync.save(first, for: "dp-000000000000") }
        var invalid = first
        invalid.pages = []
        #expect(throws: SyncError.invalidLayout("0 pages")) { try rig.sync.save(invalid, for: rig.deviceId) }
    }

    @Test func mismatchedFirmwareGetsNothing() async throws {
        let record = DeckRecord(deviceId: "dp-a1b2c3d4e5f6", layout: LayoutDocument(layoutId: ourId, pages: twoPages()),
                                sendRequested: true)
        let rig = Rig(records: [record])
        let deck = FakeDeck()
        deck.hello.protocolVersion = 99
        deck.connect(rig.registry)
        #expect(await eventually { rig.sync.deck(rig.deviceId)?.firmwareMismatch == true })
        deck.announce()
        try await Task.sleep(for: .milliseconds(150))
        #expect(!deck.received.contains { if case .layoutBegin = $0.body { true } else { false } })
        #expect(rig.status == SyncStatus(.pending))
    }
}
