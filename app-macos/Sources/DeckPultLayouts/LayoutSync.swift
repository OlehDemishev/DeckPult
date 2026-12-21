import DeckPultLink
import DeckPultProtocol
import Foundation
import Observation
import os

/// Keeps the documents on this computer and the layouts on the decks in step (docs/EDITOR.md, "Keeping computer and
/// deck in step"): the decision table, send, icon upload, pull, conflicts, failures and progress. Also remembers every
/// deck that ever connected (its last `Hello` and the user's name for it).
///
/// Main-actor isolated like `DeviceRegistry`, whose ordered event stream drives it. At most one transfer (send, pull or
/// icon upload) runs per deck, always on one link: if the deck's best link changes, the transfer fails and starts again
/// on the next `LayoutState`.
@MainActor
@Observable
public final class LayoutSync {
    /// Every known deck, sorted by name.
    public private(set) var decks: [KnownDeck] = []

    @ObservationIgnored public let store: DocumentStore
    @ObservationIgnored private let registry: DeviceRegistry
    @ObservationIgnored private let timings: SyncTimings
    @ObservationIgnored private let defaultName: @MainActor (String) -> String
    @ObservationIgnored private var records: [String: DeckRecord] = [:]
    @ObservationIgnored private var runtime: [String: Runtime] = [:]
    @ObservationIgnored private var observers: [UUID: @MainActor (LayoutEvent) -> Void] = [:]
    @ObservationIgnored private var consumer: Task<Void, Never>?
    @ObservationIgnored private var lastStatus: [String: SyncStatus] = [:]
    @ObservationIgnored private var nextTransferID = 1

    static let log = Logger(subsystem: "org.deckpult.app", category: "sync")

    /// What the decision table says (docs/EDITOR.md).
    public enum Decision: Sendable, Equatable {
        case nothing, pull, send, conflict
    }

    /// Per deck, not stored.
    private struct Runtime {
        /// The deck's latest `LayoutState` (kept across a change of link; cleared when the deck is gone).
        var deckState: DPLayoutState?
        var transfer: Transfer?
        var conflict = false
        var failure: SyncFailure?
        /// The user resolved a conflict while the deck was away: do this on the next `LayoutState`.
        var resolution: ConflictSide?
        /// Counts `layout.send` requests, so that one made during a send is not lost when that send succeeds.
        var sendGeneration = 0
        /// Icons uploaded or refused on `iconLink`; not tried again on it.
        var iconLink: LinkID?
        var iconsDone: Set<String> = []
    }

    private enum Step {
        /// Send: message `index` of `bodies`, waiting for an `ack` of `seq`.
        case send(bodies: [DPEnvelope.OneOf_Body], index: Int, seq: UInt32)
        /// Pull: waiting for page `index`.
        case pullPage(index: Int, seq: UInt32)
        /// Pull: reading icon `ids[index]`, `data` so far.
        case pullIcon(ids: [String], index: Int, data: Data, seq: UInt32)
        /// Icon upload: chunk at `offset` sent as `seq`.
        case upload(id: String, file: Data, offset: Int, seq: UInt32)
    }

    private final class Transfer {
        let id: Int
        let link: LinkID
        var step: Step
        /// Every seq this transfer sent: an `Error` answering one of them fails it.
        var sent: Set<UInt32> = []
        var timeout: Task<Void, Never>?
        /// Send: what is being sent, its revision and the request it answers.
        var document: LayoutDocument?
        var revision: UInt32 = 0
        var generation = 0
        /// Pull: the state being read and the pages so far.
        var source = DPLayoutState()
        var pages: [DPPage] = []
        /// Pull: the document as it was when the pull started (edits made meanwhile make a conflict).
        var before: LayoutDocument?

        init(id: Int, link: LinkID, step: Step) {
            self.id = id
            self.link = link
            self.step = step
        }

        var isSend: Bool { if case .send = step { true } else { false } }
        var isUpload: Bool { if case .upload = step { true } else { false } }
        var isPull: Bool {
            switch step {
            case .pullPage, .pullIcon: true
            default: false
            }
        }
    }

    public init(store: DocumentStore, registry: DeviceRegistry, timings: SyncTimings = .standard,
                defaultName: @escaping @MainActor (String) -> String = { $0 }) {
        self.store = store
        self.registry = registry
        self.timings = timings
        self.defaultName = defaultName
    }

    // MARK: - Start and stop

    /// Reads the files, deletes icons no document uses and follows the registry. Call once.
    public func start() {
        guard consumer == nil else { return }
        store.removeTemporaryFiles()
        records = store.loadDecks()
        let used = Set(records.values.flatMap { IconFile.uploadedIds(in: $0.layout?.pages ?? []) })
        store.deleteIcons(notIn: used)
        // Decks that connected before the engine started.
        for device in registry.devices { remember(device.hello) }
        let events = registry.events()
        consumer = Task { [weak self] in
            for await event in events {
                guard let self else { return }
                self.handle(event)
            }
        }
        publish()
    }

    public func stop() {
        consumer?.cancel()
        consumer = nil
        for deviceId in runtime.keys { runtime[deviceId]?.transfer?.timeout?.cancel() }
    }

    // MARK: - Observing

    @discardableResult
    public func observe(_ handler: @escaping @MainActor (LayoutEvent) -> Void) -> UUID {
        let key = UUID()
        observers[key] = handler
        return key
    }

    public func removeObserver(_ key: UUID) { observers[key] = nil }

    // MARK: - API (editor bridge, menu)

    public func deck(_ deviceId: String) -> KnownDeck? { decks.first { $0.deviceId == deviceId } }

    /// The deck's latest `LayoutState`, nil while it is away or has not sent one.
    public func deckLayoutState(_ deviceId: String) -> DPLayoutState? { runtime[deviceId]?.deckState }

    public func document(for deviceId: String) throws(SyncError) -> (layout: LayoutDocument?, sync: SyncStatus) {
        guard let record = records[deviceId] else { throw .notFound }
        return (record.layout, status(deviceId))
    }

    /// Stores the editor's document (not sent). Assigns the layout id if it has none; keeps the app's revision.
    @discardableResult
    public func save(_ incoming: LayoutDocument, for deviceId: String) throws(SyncError) -> LayoutDocument {
        guard var record = records[deviceId] else { throw .notFound }
        do throws(LayoutError) {
            try incoming.validate()
        } catch {
            throw .invalidLayout(error.detail)
        }
        var document = incoming
        if let current = record.layout {
            document.layoutId = current.layoutId
            document.revision = current.revision
            if !current.hasSameContent(as: document) { record.edited = true }
        } else {
            document.layoutId = Self.isFreshLayoutId(document.layoutId, records: records)
                ? document.layoutId : UUID().uuidString.lowercased()
            document.revision = 0
            record.edited = true
        }
        record.layout = document
        try persist(record)
        decideAfterUserAction(deviceId, automatic: true)
        return document
    }

    /// The user pressed "Send to deck": sent now if possible, else on the next connection.
    public func requestSend(for deviceId: String) throws(SyncError) {
        guard var record = records[deviceId] else { throw .notFound }
        guard record.layout != nil else { throw .notFound }
        if runtime[deviceId]?.conflict == true { throw .busy("conflict: use layout.resolve") }
        record.sendRequested = true
        try persist(record)
        runtime[deviceId, default: Runtime()].sendGeneration += 1
        runtime[deviceId]?.failure = nil
        decideAfterUserAction(deviceId, automatic: false)
    }

    /// Ends a conflict: `computer` sends this document over the deck's layout, `deck` reads the deck's layout back
    /// and drops the edits here.
    public func resolve(_ deviceId: String, keep side: ConflictSide) throws(SyncError) {
        guard var record = records[deviceId] else { throw .notFound }
        if side == .computer {
            guard record.layout != nil else { throw .notFound }
            record.sendRequested = true
            try persist(record)
            runtime[deviceId, default: Runtime()].sendGeneration += 1
        }
        var state = runtime[deviceId, default: Runtime()]
        state.conflict = false
        state.failure = nil
        state.resolution = side
        runtime[deviceId] = state
        decideAfterUserAction(deviceId, automatic: false)
    }

    /// Sets the deck's name; nil or blank = back to the default name.
    public func rename(_ deviceId: String, to name: String?) throws(SyncError) {
        guard var record = records[deviceId] else { throw .notFound }
        let trimmed = name?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        record.name = trimmed.isEmpty ? nil : trimmed
        try persist(record)
        publish(devicesChanged: true)
    }

    /// Forgets a deck that is not connected: document, name and stored `Hello`. (The caller deletes its Wi-Fi key.)
    public func forget(_ deviceId: String) throws(SyncError) {
        guard records[deviceId] != nil else { throw .notFound }
        guard !isConnected(deviceId) else { throw .busy("the deck is connected") }
        do {
            try store.deleteDeck(deviceId)
        } catch {
            throw .storage(String(describing: error))
        }
        records[deviceId] = nil
        runtime[deviceId] = nil
        lastStatus[deviceId] = nil
        publish(devicesChanged: true)
    }

    public func putIcon(_ data: Data) throws(SyncError) -> String {
        do throws(IconFile.Problem) {
            try IconFile.validate(data)
        } catch {
            throw .invalidIcon(String(describing: error))
        }
        do {
            return try store.putIcon(data)
        } catch {
            throw .storage(String(describing: error))
        }
    }

    public func icon(_ iconId: String) throws(SyncError) -> Data {
        guard let data = store.icon(iconId) else { throw .notFound }
        return data
    }

    // MARK: - The decision table

    /// docs/EDITOR.md: what to do when the deck says `deck` and this computer has `record`.
    public nonisolated static func decide(deck: DPLayoutState, record: DeckRecord?) -> Decision {
        let deckId = deck.layoutID
        let deckEmpty = deckId.isEmpty || deck.pageCount == 0
        guard let record, let document = record.layout else {
            return deckEmpty ? .nothing : .pull
        }
        let neverSent = record.syncedRevision == 0
        if deckEmpty || deckId == LayoutDocument.defaultLayoutId {
            return neverSent && !record.sendRequested ? .nothing : .send
        }
        if deckId == document.layoutId {
            if deck.revision == record.syncedRevision { return record.sendRequested ? .send : .nothing }
            return record.edited ? .conflict : .pull
        }
        // Another layout. A send the user asked for is treated like an edit: never dropped silently.
        return neverSent && !record.edited && !record.sendRequested ? .pull : .conflict
    }

    // MARK: - Registry events

    private func handle(_ event: RegistryEvent) {
        switch event {
        case .linkUp(_, _, let hello):
            remember(hello)
            publish(devicesChanged: true)
        case .linkDown(let deviceId, let link):
            if let transfer = runtime[deviceId]?.transfer, transfer.link == link {
                fail(deviceId, transfer.isUpload ? nil : .link)
            }
            if !isConnected(deviceId) { runtime[deviceId]?.deckState = nil }
            publish(devicesChanged: true)
        case .message(let message):
            receive(message)
        }
    }

    private func remember(_ hello: DPHello) {
        let deviceId = hello.deviceID
        guard SessionMachine.isValidDeviceId(deviceId) else { return }
        var record = records[deviceId] ?? DeckRecord(deviceId: deviceId)
        guard record.hello != hello || records[deviceId] == nil else { return }
        record.hello = hello
        do {
            try persist(record)
        } catch {
            // Kept in memory; the next change tries to write again.
            records[deviceId] = record
        }
    }

    private func receive(_ message: ReceivedMessage) {
        let deviceId = message.deviceId
        guard records[deviceId] != nil else { return }
        let envelope = message.envelope
        var isLayoutState = false
        if case .layoutState(let state) = envelope.body {
            isLayoutState = true
            runtime[deviceId, default: Runtime()].deckState = state
        }
        var finished = false
        if let transfer = runtime[deviceId]?.transfer {
            if transfer.link != message.linkID {
                // The deck now talks on another link: this transfer cannot be confirmed any more.
                if isLayoutState {
                    fail(deviceId, transfer.isUpload ? nil : .link)
                }
            } else {
                finished = advance(deviceId, transfer, with: envelope)
            }
        }
        if runtime[deviceId]?.transfer == nil, isLayoutState || finished {
            decide(deviceId)
        }
        publish()
    }

    // MARK: - Deciding

    private func isConnected(_ deviceId: String) -> Bool {
        registry.devices.contains { $0.id == deviceId }
    }

    private func isCompatible(_ deviceId: String) -> Bool {
        registry.devices.first { $0.id == deviceId }.map { !$0.firmwareMismatch } ?? false
    }

    private func decideAfterUserAction(_ deviceId: String, automatic: Bool) {
        // A save after a failure waits for the deck or the user, so a rejected layout is not sent again on every edit.
        if automatic, runtime[deviceId]?.failure != nil {
            publish()
            return
        }
        if runtime[deviceId]?.transfer == nil { decide(deviceId) }
        publish()
    }

    /// Runs the decision table against the deck's latest `LayoutState`, unless a transfer runs.
    private func decide(_ deviceId: String) {
        guard runtime[deviceId]?.transfer == nil, let deck = runtime[deviceId]?.deckState,
              isConnected(deviceId), isCompatible(deviceId), let record = records[deviceId]
        else { return }
        var state = runtime[deviceId]!
        var decision = Self.decide(deck: deck, record: record)
        if let resolution = state.resolution {
            decision = resolution == .computer ? .send : (deck.pageCount > 0 ? .pull : .nothing)
            state.resolution = nil
        }
        state.conflict = decision == .conflict
        if decision != .nothing { state.failure = nil }
        runtime[deviceId] = state
        switch decision {
        case .nothing: uploadMissingIcon(deviceId, deck: deck)
        case .conflict: Self.log.info("\(deviceId, privacy: .public): conflict, asking the user")
        case .send: startSend(deviceId, deck: deck)
        case .pull: startPull(deviceId, deck: deck)
        }
    }

    // MARK: - Send

    private func startSend(_ deviceId: String, deck: DPLayoutState) {
        guard let record = records[deviceId], let document = record.layout, let link = registry.bestLinkID(for: deviceId)
        else { return }
        let revision = max(document.revision, deck.revision) &+ 1
        var bodies: [DPEnvelope.OneOf_Body] = [
            .layoutBegin(.with {
                $0.layoutID = document.layoutId
                $0.revision = revision
                $0.pageCount = UInt32(document.pages.count)
                $0.startPageID = document.startPageId
                $0.rotation = document.rotation
                $0.wallpaper = document.wallpaper
                $0.transition = document.transition
            }),
        ]
        for (index, page) in document.pages.enumerated() {
            bodies.append(.layoutPage(.with {
                $0.revision = revision
                $0.index = UInt32(index)
                $0.page = page
            }))
        }
        bodies.append(.layoutCommit(.with { $0.revision = revision }))
        let transfer = newTransfer(link: link, step: .send(bodies: bodies, index: 0, seq: 0))
        transfer.document = document
        transfer.revision = revision
        transfer.generation = runtime[deviceId]?.sendGeneration ?? 0
        runtime[deviceId]?.transfer = transfer
        Self.log.info("\(deviceId, privacy: .public): sending revision \(revision) (\(document.pages.count) pages)")
        sendStep(deviceId, transfer)
    }

    /// Sends the current message of a send and the `Ping` that confirms it (docs/LINK.md, rule 7).
    private func sendStep(_ deviceId: String, _ transfer: Transfer) {
        guard case .send(let bodies, let index, _) = transfer.step else { return }
        guard let seq = transmit(bodies[index], deviceId, transfer), transmit(ping(), deviceId, transfer) != nil else {
            return
        }
        transfer.step = .send(bodies: bodies, index: index, seq: seq)
        armTimeout(deviceId, transfer)
    }

    // MARK: - Pull

    private func startPull(_ deviceId: String, deck: DPLayoutState) {
        guard let link = registry.bestLinkID(for: deviceId) else { return }
        let transfer = newTransfer(link: link, step: .pullPage(index: 0, seq: 0))
        transfer.source = deck
        transfer.before = records[deviceId]?.layout
        runtime[deviceId]?.transfer = transfer
        Self.log.info("\(deviceId, privacy: .public): reading revision \(deck.revision) back (\(deck.pageCount) pages)")
        requestPage(deviceId, transfer, index: 0)
    }

    private func requestPage(_ deviceId: String, _ transfer: Transfer, index: Int) {
        let body = DPEnvelope.OneOf_Body.layoutPageRequest(.with {
            $0.revision = transfer.source.revision
            $0.index = UInt32(index)
        })
        guard let seq = transmit(body, deviceId, transfer) else { return }
        transfer.step = .pullPage(index: index, seq: seq)
        armTimeout(deviceId, transfer)
    }

    private func requestIcon(_ deviceId: String, _ transfer: Transfer, ids: [String], index: Int, data: Data) {
        guard index < ids.count else { return finish(deviceId) }
        let body = DPEnvelope.OneOf_Body.iconRequest(.with {
            $0.iconID = ids[index]
            $0.offset = UInt32(data.count)
        })
        guard let seq = transmit(body, deviceId, transfer) else { return }
        transfer.step = .pullIcon(ids: ids, index: index, data: data, seq: seq)
        armTimeout(deviceId, transfer)
    }

    /// All pages are there: store the document (unless it was edited meanwhile), then read the icons it lacks.
    private func pulledPages(_ deviceId: String, _ transfer: Transfer) {
        guard var record = records[deviceId] else { return finish(deviceId) }
        if record.layout != transfer.before, record.edited {
            Self.log.info("\(deviceId, privacy: .public): edited while reading the deck's layout: conflict")
            transfer.timeout?.cancel()
            runtime[deviceId]?.transfer = nil
            runtime[deviceId]?.conflict = true
            return
        }
        let source = transfer.source
        let fromDefault = source.layoutID == LayoutDocument.defaultLayoutId
        let document = LayoutDocument(
            layoutId: fromDefault ? UUID().uuidString.lowercased() : source.layoutID,
            revision: source.revision, startPageId: source.startPageID, rotation: source.rotation,
            wallpaper: source.wallpaper, transition: source.transition,
            pages: transfer.pages)
        record.layout = document
        record.syncedRevision = fromDefault ? 0 : source.revision
        record.edited = false
        record.sendRequested = false
        do {
            try persist(record)
        } catch {
            Self.log.error("\(deviceId, privacy: .public): cannot store the deck's layout: \(String(describing: error), privacy: .public)")
            transfer.timeout?.cancel()
            runtime[deviceId]?.transfer = nil
            runtime[deviceId]?.failure = .rejected
            return
        }
        emit(.layoutChanged(deviceId: deviceId, layout: document))
        let missing = IconFile.uploadedIds(in: document.pages).filter { !store.hasIcon($0) }
        requestIcon(deviceId, transfer, ids: missing, index: 0, data: Data())
    }

    // MARK: - Icon upload

    /// While the deck lists an icon this computer has and has not sent on this link, uploads the first such icon.
    private func uploadMissingIcon(_ deviceId: String, deck: DPLayoutState) {
        guard let link = registry.bestLinkID(for: deviceId) else { return }
        if runtime[deviceId]?.iconLink != link {
            runtime[deviceId]?.iconLink = link
            runtime[deviceId]?.iconsDone = []
        }
        let done = runtime[deviceId]?.iconsDone ?? []
        for id in deck.missingIcons where IconFile.isUploadedId(id) && !done.contains(id) {
            guard let file = store.icon(id) else { continue }
            runtime[deviceId]?.iconsDone.insert(id)
            let transfer = newTransfer(link: link, step: .upload(id: id, file: file, offset: 0, seq: 0))
            runtime[deviceId]?.transfer = transfer
            Self.log.info("\(deviceId, privacy: .public): uploading icon \(id, privacy: .public)")
            uploadChunk(deviceId, transfer, id: id, file: file, offset: 0)
            return
        }
    }

    private func uploadChunk(_ deviceId: String, _ transfer: Transfer, id: String, file: Data, offset: Int) {
        let end = min(file.count, offset + IconFile.chunkSize)
        let body = DPEnvelope.OneOf_Body.iconChunk(.with {
            $0.iconID = id
            $0.offset = UInt32(offset)
            $0.totalSize = UInt32(file.count)
            $0.data = file.subdata(in: offset..<end)
        })
        guard let seq = transmit(body, deviceId, transfer), transmit(ping(), deviceId, transfer) != nil else { return }
        transfer.step = .upload(id: id, file: file, offset: offset, seq: seq)
        armTimeout(deviceId, transfer)
    }

    // MARK: - Answers

    /// Feeds one message from the transfer's link into it. Returns true when the transfer ended successfully.
    private func advance(_ deviceId: String, _ transfer: Transfer, with envelope: DPEnvelope) -> Bool {
        if case .error(let error) = envelope.body, transfer.sent.contains(error.inReplyTo) {
            return answered(deviceId, transfer, error: error)
        }
        switch transfer.step {
        case .send(let bodies, let index, let seq):
            if index == bodies.count - 1, case .layoutState(let state) = envelope.body,
               state.layoutID == transfer.document?.layoutId, state.revision == transfer.revision {
                sendSucceeded(deviceId, transfer)
                return true
            }
            guard seq != 0, envelope.ack >= seq else { return false }
            if index == bodies.count - 1 {
                // The commit was handled, but no LayoutState with the new revision came first: not taken.
                Self.log.error("\(deviceId, privacy: .public): commit not confirmed by LayoutState")
                fail(deviceId, .rejected)
                return false
            }
            transfer.step = .send(bodies: bodies, index: index + 1, seq: 0)
            sendStep(deviceId, transfer)
            publish()
            return false

        case .pullPage(let index, _):
            if case .layoutState(let state) = envelope.body, state.revision != transfer.source.revision
                || state.layoutID != transfer.source.layoutID {
                // The deck's layout changed under the pull: start again from this state.
                end(deviceId)
                return true
            }
            guard case .layoutPage(let page) = envelope.body, page.index == UInt32(index),
                  page.revision == transfer.source.revision
            else { return false }
            transfer.pages.append(page.page)
            if transfer.pages.count < Int(transfer.source.pageCount) {
                requestPage(deviceId, transfer, index: index + 1)
                publish()
            } else {
                pulledPages(deviceId, transfer)
            }
            return false

        case .pullIcon(let ids, let index, let data, _):
            guard case .iconChunk(let chunk) = envelope.body, chunk.iconID == ids[index],
                  chunk.offset == UInt32(data.count), !chunk.data.isEmpty
            else { return false }
            var data = data
            data.append(chunk.data)
            let total = Int(chunk.totalSize)
            if total > IconFile.maxSize || data.count > total {
                requestIcon(deviceId, transfer, ids: ids, index: index + 1, data: Data())
            } else if data.count == total {
                if (try? IconFile.validate(data, id: ids[index])) != nil {
                    _ = try? store.putIcon(data)
                } else {
                    Self.log.error("\(deviceId, privacy: .public): icon \(ids[index], privacy: .public) from the deck is damaged")
                }
                requestIcon(deviceId, transfer, ids: ids, index: index + 1, data: Data())
            } else {
                requestIcon(deviceId, transfer, ids: ids, index: index, data: data)
            }
            publish()
            return runtime[deviceId]?.transfer == nil

        case .upload(let id, let file, let offset, let seq):
            guard seq != 0, envelope.ack >= seq else { return false }
            let next = offset + IconFile.chunkSize
            if next < file.count {
                uploadChunk(deviceId, transfer, id: id, file: file, offset: next)
                return false
            }
            end(deviceId)
            return true
        }
    }

    /// An `Error` answered one of the transfer's messages.
    private func answered(_ deviceId: String, _ transfer: Transfer, error: DPError) -> Bool {
        Self.log.error(
            "\(deviceId, privacy: .public): deck answered \(String(describing: error.code), privacy: .public): \(error.message, privacy: .public)")
        switch transfer.step {
        case .send:
            fail(deviceId, error.code == .storageFull ? .storageFull : .rejected)
            return false
        case .pullPage:
            if error.code == .badLayout {
                // The layout changed meanwhile: start again from the next LayoutState.
                end(deviceId)
                return false
            }
            fail(deviceId, .rejected)
            return false
        case .pullIcon(let ids, let index, _, _):
            // The deck lacks this icon: the tile shows its label until then.
            requestIcon(deviceId, transfer, ids: ids, index: index + 1, data: Data())
            return runtime[deviceId]?.transfer == nil
        case .upload:
            // Not tried again on this link (it is already in iconsDone).
            end(deviceId)
            return false
        }
    }

    private func sendSucceeded(_ deviceId: String, _ transfer: Transfer) {
        guard var record = records[deviceId], let sent = transfer.document else { return end(deviceId) }
        let revision = transfer.revision
        Self.log.info("\(deviceId, privacy: .public): revision \(revision) is on the deck")
        if var current = record.layout {
            // Edits saved during the send stay edited.
            record.edited = !current.hasSameContent(as: sent)
            current.revision = revision
            record.layout = current
        }
        record.syncedRevision = revision
        // A send requested again during this one is still due.
        record.sendRequested = record.sendRequested && runtime[deviceId]?.sendGeneration != transfer.generation
        do {
            try persist(record)
        } catch {
            records[deviceId] = record
        }
        end(deviceId)
    }

    // MARK: - Transfer helpers

    private func newTransfer(link: LinkID, step: Step) -> Transfer {
        defer { nextTransferID += 1 }
        return Transfer(id: nextTransferID, link: link, step: step)
    }

    private func ping() -> DPEnvelope.OneOf_Body {
        .ping(.with { $0.timestampMs = UInt64(Date().timeIntervalSince1970 * 1000) })
    }

    /// Sends one message of a transfer on its link. On failure the transfer has failed and nil is returned.
    private func transmit(_ body: DPEnvelope.OneOf_Body, _ deviceId: String, _ transfer: Transfer) -> UInt32? {
        do {
            let sent = try registry.sendTracked(body, to: deviceId, on: transfer.link)
            transfer.sent.insert(sent.seq)
            return sent.seq
        } catch {
            Self.log.error("\(deviceId, privacy: .public): cannot send: \(String(describing: error), privacy: .public)")
            fail(deviceId, transfer.isUpload ? nil : (error == .tooLarge ? .rejected : .link))
            return nil
        }
    }

    private func armTimeout(_ deviceId: String, _ transfer: Transfer) {
        transfer.timeout?.cancel()
        let id = transfer.id
        let delay = timings.answerTimeout
        transfer.timeout = Task { [weak self] in
            try? await Task.sleep(for: delay)
            guard !Task.isCancelled, let self, self.runtime[deviceId]?.transfer?.id == id else { return }
            Self.log.error("\(deviceId, privacy: .public): no answer from the deck in time")
            self.fail(deviceId, transfer.isUpload ? nil : .timeout)
            self.publish()
        }
    }

    /// Ends the deck's transfer without a failure.
    private func end(_ deviceId: String) {
        runtime[deviceId]?.transfer?.timeout?.cancel()
        runtime[deviceId]?.transfer = nil
    }

    private func finish(_ deviceId: String) { end(deviceId) }

    /// Ends the deck's transfer as failed (nil: quietly, for icon uploads). A failed send stays requested and is tried
    /// again on the next `LayoutState`.
    private func fail(_ deviceId: String, _ failure: SyncFailure?) {
        guard runtime[deviceId]?.transfer != nil else { return }
        end(deviceId)
        if let failure {
            Self.log.error("\(deviceId, privacy: .public): transfer failed: \(failure.rawValue, privacy: .public)")
            runtime[deviceId]?.failure = failure
        }
    }

    // MARK: - State

    private func persist(_ record: DeckRecord) throws(SyncError) {
        do {
            try store.save(record)
        } catch {
            Self.log.error("cannot store \(record.deviceId, privacy: .public): \(String(describing: error), privacy: .public)")
            throw .storage(String(describing: error))
        }
        records[record.deviceId] = record
    }

    private static func isFreshLayoutId(_ id: String, records: [String: DeckRecord]) -> Bool {
        guard let uuid = UUID(uuidString: id), uuid.uuidString.lowercased() == id.lowercased(),
              id.lowercased() != LayoutDocument.defaultLayoutId
        else { return false }
        return !records.values.contains { $0.layout?.layoutId == id }
    }

    /// The sync state of a deck now.
    public func status(_ deviceId: String) -> SyncStatus {
        guard let record = records[deviceId] else { return SyncStatus(.none) }
        let state = runtime[deviceId] ?? Runtime()
        if let transfer = state.transfer {
            switch transfer.step {
            case .send(let bodies, let index, _):
                return SyncStatus(.sending, progress: Double(index) / Double(bodies.count))
            case .pullPage:
                let total = max(1, Int(transfer.source.pageCount))
                return SyncStatus(.pulling, progress: Double(transfer.pages.count) / Double(total))
            case .pullIcon(let ids, let index, _, _):
                let total = Int(transfer.source.pageCount) + ids.count
                return SyncStatus(.pulling, progress: Double(transfer.pages.count + index) / Double(max(1, total)))
            case .upload:
                break
            }
        }
        if state.conflict { return SyncStatus(.conflict) }
        if let failure = state.failure { return SyncStatus(.failed, error: failure) }
        guard let document = record.layout else { return SyncStatus(.none) }
        if record.sendRequested { return SyncStatus(.pending) }
        if record.syncedRevision == 0 || record.edited { return SyncStatus(.draft) }
        if let deck = state.deckState, isConnected(deviceId),
           deck.layoutID != document.layoutId || deck.revision != record.syncedRevision {
            return SyncStatus(.draft)
        }
        return SyncStatus(.synced)
    }

    private func emit(_ event: LayoutEvent) {
        for observer in observers.values { observer(event) }
    }

    /// Rebuilds `decks` and tells observers what changed.
    private func publish(devicesChanged force: Bool = false) {
        let live = Dictionary(registry.devices.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        let rebuilt = records.values.map { record -> KnownDeck in
            let device = live[record.deviceId]
            return KnownDeck(
                deviceId: record.deviceId,
                name: record.name ?? defaultName(record.deviceId),
                customName: record.name,
                hello: device?.hello ?? record.hello,
                connected: device != nil,
                link: device?.activeLink,
                firmwareMismatch: device?.firmwareMismatch ?? false,
                sync: status(record.deviceId))
        }
        .sorted { a, b in
            let order = a.name.localizedStandardCompare(b.name)
            return order == .orderedSame ? a.deviceId < b.deviceId : order == .orderedAscending
        }

        let withoutSync = { (decks: [KnownDeck]) in decks.map { deck -> KnownDeck in
            var deck = deck
            deck.sync = SyncStatus(.none)
            return deck
        } }
        let devicesChanged = force || withoutSync(rebuilt) != withoutSync(decks)
        if rebuilt != decks { decks = rebuilt }
        if devicesChanged { emit(.devicesChanged) }
        for deck in rebuilt where lastStatus[deck.deviceId] != deck.sync {
            lastStatus[deck.deviceId] = deck.sync
            emit(.syncChanged(deviceId: deck.deviceId, sync: deck.sync))
        }
    }
}
