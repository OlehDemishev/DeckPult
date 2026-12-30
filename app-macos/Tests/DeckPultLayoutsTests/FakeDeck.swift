import CryptoKit
import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import Foundation
import SwiftProtobuf
import os

let testIdentity = HostIdentity(hostId: "3f2b8c1e-5d47-4a90-9c6e-1b7a2d8e4f05", hostName: "Test Mac", appVersion: "0.0.0-test")

let repoRoot = URL(filePath: #filePath)
    .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()

/// The golden icons of tests/icons/good, by id.
let goodIcons: [String: Data] = {
    let folder = repoRoot.appending(path: "tests/icons/good")
    let names = (try? FileManager.default.contentsOfDirectory(atPath: folder.path)) ?? []
    return Dictionary(uniqueKeysWithValues: names.map { (String($0.prefix(22)), try! Data(contentsOf: folder.appending(path: $0))) })
}()

/// The largest golden icon (more than four chunks) and the smallest.
let bigIcon = goodIcons.max { $0.value.count < $1.value.count }!
let smallIcon = goodIcons.min { $0.value.count < $1.value.count }!

/// Polls until a condition holds, failing after a timeout.
@MainActor
func eventually(timeout: Duration = .seconds(30), _ condition: @MainActor () -> Bool) async -> Bool {
    let deadline = ContinuousClock.now + timeout
    while ContinuousClock.now < deadline {
        if condition() { return true }
        try? await Task.sleep(for: .milliseconds(5))
    }
    return condition()
}

/// A fresh, empty data folder in the temporary directory (never the user's Application Support).
func scratchFolder() -> URL {
    let url = FileManager.default.temporaryDirectory.appending(path: "deckpult-tests-\(UUID().uuidString)", directoryHint: .isDirectory)
    try! FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
    return url
}

func page(_ id: String, tiles: [DPTile] = [], cols: UInt32 = 3, rows: UInt32 = 2) -> DPPage {
    .with {
        $0.pageID = id
        $0.name = id.capitalized
        $0.cols = cols
        $0.rows = rows
        $0.tiles = tiles
    }
}

func tile(_ id: String, col: UInt32 = 0, row: UInt32 = 0, icon: String = "", label: String = "") -> DPTile {
    .with {
        $0.keyID = id
        $0.col = col
        $0.row = row
        $0.colSpan = 1
        $0.rowSpan = 1
        $0.kind = .hid
        $0.label = label
        $0.iconID = icon
        $0.hidActions = [.with { $0.text = "secret text" }]
    }
}

/// A transport between the registry and a `FakeDeck`. What the host sends is queued and handled by the deck in order,
/// after the registry's call returned (as with a real transport).
final class FakeDeckChannel: LinkChannel, @unchecked Sendable {
    let kind: LinkKind
    let name: String
    let events: AsyncStream<ChannelEvent>
    let continuation: AsyncStream<ChannelEvent>.Continuation
    weak var deck: FakeDeck?
    private let inbox = OSAllocatedUnfairLock(initialState: (queue: [Data](), scheduled: false, closed: false))

    init(kind: LinkKind, deck: FakeDeck) {
        self.kind = kind
        self.name = "fake-\(kind)"
        self.deck = deck
        (events, continuation) = AsyncStream.makeStream(of: ChannelEvent.self)
    }

    func send(_ envelope: Data) {
        let schedule = inbox.withLock { state -> Bool in
            guard !state.closed else { return false }
            state.queue.append(envelope)
            defer { state.scheduled = true }
            return !state.scheduled
        }
        guard schedule else { return }
        Task { @MainActor [weak self] in self?.drain() }
    }

    @MainActor private func drain() {
        while true {
            let next = inbox.withLock { state -> Data? in
                if state.queue.isEmpty {
                    state.scheduled = false
                    return nil
                }
                return state.queue.removeFirst()
            }
            guard let next else { return }
            deck?.receive(next, on: self)
        }
    }

    func close(_ reason: CloseReason) {
        let first = inbox.withLock { state -> Bool in
            defer { state.closed = true }
            return !state.closed
        }
        guard first else { return }
        continuation.yield(.closed(reason))
        continuation.finish()
        Task { @MainActor [weak self] in
            guard let self else { return }
            self.deck?.lost(self)
        }
    }

    var isClosed: Bool { inbox.withLock { $0.closed } }

    /// The deck's side: one envelope to the host.
    func deliver(_ envelope: DPEnvelope) {
        continuation.yield(.envelope(try! envelope.serializedData()))
    }
}

/// A deck in the test: the device side of docs/EDITOR.md and LINK.md (like tools/virtual-deck), with knobs for
/// failures. Talks to the real `DeviceRegistry` through `FakeDeckChannel`s.
@MainActor
final class FakeDeck {
    struct Layout: Equatable {
        var layoutId: String
        var revision: UInt32
        var startPageId: String
        var rotation: UInt32 = 0
        var pages: [DPPage]
    }

    final class Link {
        let channel: FakeDeckChannel
        var seq: UInt32 = 0
        var lastReceived: UInt32 = 0
        var helloAcked = false
        var staged: (begin: DPLayoutBegin, pages: [DPPage?])?
        var pendingIcon: (id: String, data: Data, total: Int)?
        init(channel: FakeDeckChannel) { self.channel = channel }
    }

    let deviceId: String
    var hello: DPHello
    var layout: Layout?
    var icons: [String: Data] = [:]
    var links: [Link] = []
    /// Everything the host sent, in order.
    var received: [DPEnvelope] = []

    // Knobs.
    /// Answer `LayoutPage` number n with this error.
    var pageError: (index: Int, code: DPErrorCode)?
    /// Answer every `IconChunk` with this error.
    var iconError: DPErrorCode?
    /// Do not answer page and icon requests (a pull times out).
    var ignoreRequests = false
    /// Called for every message before it is handled; return false to swallow it.
    var intercept: ((DPEnvelope, Link) -> Bool)?
    /// Messages held back while `holding` is set, handled by `release()`.
    var holding = false
    private var held: [(DPEnvelope, Link)] = []

    init(deviceId: String = "dp-a1b2c3d4e5f6", layout: Layout? = nil, icons: [String: Data] = [:]) {
        self.deviceId = deviceId
        self.layout = layout
        self.icons = icons
        hello = .with {
            $0.protocolVersion = DeckPultProtocol.version
            $0.firmwareVersion = "0.3.0"
            $0.deviceID = deviceId
            $0.boardID = "lcdwiki-es3c35p"
            $0.width = 480
            $0.height = 320
            $0.shape = .rect
            $0.capabilities = .with {
                $0.usbHid = true
                $0.ble = true
                $0.wifi = true
                $0.questions = true
            }
        }
    }

    /// Opens a link to the registry; the deck says Hello at once.
    @discardableResult
    func connect(_ registry: DeviceRegistry, kind: LinkKind = .wifi) -> FakeDeckChannel {
        let channel = FakeDeckChannel(kind: kind, deck: self)
        let link = Link(channel: channel)
        links.append(link)
        registry.adopt(channel, events: channel.events, opening: .deckSendsHello)
        send(.hello(hello), on: link)
        return channel
    }

    /// Ends every link (unplugged).
    func disconnectAll() {
        for link in links { link.channel.close(.transportClosed) }
        links.removeAll()
    }

    func disconnect(_ kind: LinkKind) {
        for link in links where link.channel.kind == kind { link.channel.close(.transportClosed) }
        links.removeAll { $0.channel.kind == kind }
    }

    var bestLink: Link? {
        links.filter { $0.helloAcked && !$0.channel.isClosed }.min { $0.channel.kind < $1.channel.kind }
    }

    func lost(_ channel: FakeDeckChannel) {
        links.removeAll { $0.channel === channel }
    }

    func release() {
        holding = false
        let messages = held
        held.removeAll()
        for (envelope, link) in messages where !link.channel.isClosed { handle(envelope, on: link) }
    }

    func missingIcons() -> [String] {
        IconFile.uploadedIds(in: layout?.pages ?? []).filter { icons[$0] == nil }
    }

    func layoutState() -> DPLayoutState {
        .with {
            $0.layoutID = layout?.layoutId ?? ""
            $0.revision = layout?.revision ?? 0
            $0.pageCount = UInt32(layout?.pages.count ?? 0)
            $0.startPageID = layout?.startPageId ?? ""
            $0.rotation = layout?.rotation ?? 0
            $0.missingIcons = Array(missingIcons().prefix(64))
        }
    }

    /// Sends `LayoutState` on the best link, as the firmware does after a change.
    func announce() {
        if let link = bestLink { send(.layoutState(layoutState()), on: link) }
    }

    // MARK: - Protocol

    fileprivate func receive(_ bytes: Data, on channel: FakeDeckChannel) {
        guard let link = links.first(where: { $0.channel === channel }),
              let envelope = try? DPEnvelope(serializedBytes: bytes)
        else { return }
        link.lastReceived = envelope.seq
        received.append(envelope)
        if let intercept, !intercept(envelope, link) { return }
        if holding {
            // Everything waits, pings too, so that no Pong acknowledges a held message early.
            held.append((envelope, link))
            return
        }
        handle(envelope, on: link)
    }

    func send(_ body: DPEnvelope.OneOf_Body, on link: Link) {
        link.seq += 1
        link.channel.deliver(.with {
            $0.seq = link.seq
            $0.ack = link.lastReceived
            $0.body = body
        })
    }

    private func fail(_ code: DPErrorCode, _ message: String, _ seq: UInt32, on link: Link) {
        send(.error(.with {
            $0.code = code
            $0.message = message
            $0.inReplyTo = seq
        }), on: link)
    }

    private func handle(_ envelope: DPEnvelope, on link: Link) {
        let seq = envelope.seq
        switch envelope.body {
        case .helloAck:
            link.helloAcked = true
            if link === bestLink { send(.layoutState(layoutState()), on: link) }
        case .ping(let ping):
            send(.pong(.with { $0.timestampMs = ping.timestampMs }), on: link)
        case .layoutBegin(let begin):
            link.staged = (begin, Array(repeating: nil, count: Int(begin.pageCount)))
        case .layoutPage(let page):
            if let pageError, pageError.index == Int(page.index) {
                link.staged = nil
                return fail(pageError.code, "page refused", seq, on: link)
            }
            guard var staged = link.staged, page.revision == staged.begin.revision, Int(page.index) < staged.pages.count
            else { return fail(.badLayout, "bad page", seq, on: link) }
            staged.pages[Int(page.index)] = page.page
            link.staged = staged
        case .layoutCommit(let commit):
            guard let staged = link.staged, commit.revision == staged.begin.revision,
                  staged.pages.allSatisfy({ $0 != nil }), !staged.pages.isEmpty
            else {
                link.staged = nil
                return fail(.badLayout, "bad commit", seq, on: link)
            }
            link.staged = nil
            layout = Layout(layoutId: staged.begin.layoutID, revision: commit.revision,
                            startPageId: staged.begin.startPageID, rotation: staged.begin.rotation, pages: staged.pages.map { $0! })
            let used = Set(IconFile.uploadedIds(in: layout!.pages))
            icons = icons.filter { used.contains($0.key) }
            send(.layoutState(layoutState()), on: link)
        case .iconChunk(let chunk):
            if let iconError {
                link.pendingIcon = nil
                return fail(iconError, "icon refused", seq, on: link)
            }
            if chunk.offset == 0 { link.pendingIcon = (chunk.iconID, Data(), Int(chunk.totalSize)) }
            guard var pending = link.pendingIcon, pending.id == chunk.iconID, pending.data.count == Int(chunk.offset)
            else {
                link.pendingIcon = nil
                return fail(.badIconChunk, "bad chunk", seq, on: link)
            }
            pending.data.append(chunk.data)
            link.pendingIcon = pending
            if pending.data.count == pending.total {
                link.pendingIcon = nil
                guard (try? IconFile.validate(pending.data, id: pending.id)) != nil else {
                    return fail(.badIconChunk, "bad icon", seq, on: link)
                }
                icons[pending.id] = pending.data
                send(.layoutState(layoutState()), on: link)
            }
        case .layoutPageRequest(let request):
            if ignoreRequests { return }
            guard let layout, request.revision == layout.revision else {
                return fail(.badLayout, "other revision", seq, on: link)
            }
            guard Int(request.index) < layout.pages.count else { return fail(.unknownPage, "no page", seq, on: link) }
            send(.layoutPage(.with {
                $0.revision = layout.revision
                $0.index = request.index
                $0.page = layout.pages[Int(request.index)]
            }), on: link)
        case .iconRequest(let request):
            if ignoreRequests { return }
            guard let icon = icons[request.iconID], Int(request.offset) < icon.count else {
                return fail(.unknownIcon, "no icon", seq, on: link)
            }
            let start = Int(request.offset)
            send(.iconChunk(.with {
                $0.iconID = request.iconID
                $0.offset = request.offset
                $0.totalSize = UInt32(icon.count)
                $0.data = icon.subdata(in: start..<min(icon.count, start + 4096))
            }), on: link)
        default:
            break
        }
    }
}
