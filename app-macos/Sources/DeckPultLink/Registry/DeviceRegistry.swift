import DeckPultProtocol
import Foundation
import Observation
import SwiftProtobuf

/// Identifies one link (one `LinkChannel`) for the lifetime of the app.
public struct LinkID: Hashable, Sendable, CustomStringConvertible {
    let raw: UInt64
    public var description: String { "link-\(raw)" }
}

/// A deck as the app shows it: one entry per `device_id`, however many links it has.
public struct DeckDevice: Identifiable, Sendable, Equatable {
    public var id: String { hello.deviceID }
    /// The latest `Hello` (from the best link).
    public var hello: DPHello
    /// Live links, best first.
    public var links: [LinkKind]
    /// The link the app sends on (the first of `links`).
    public var activeLink: LinkKind { links[0] }
    /// The deck speaks another protocol version and needs a firmware update.
    public var firmwareMismatch: Bool
    /// The deck's latest `WifiStatus`, if it sent one since it connected.
    public var wifiStatus: DPWifiStatus?
}

/// A message a deck sent, for the parts of the app that handle layouts, keys, and so on.
public struct ReceivedMessage: Sendable {
    public var deviceId: String
    public var link: LinkKind
    /// The link it arrived on: `envelope.ack` counts this link's messages only.
    public var linkID: LinkID
    public var envelope: DPEnvelope
}

/// One message the app sent: where it went and with which `seq`, so that answers (`ack`, `Error.in_reply_to`) can
/// be matched to it.
public struct SentMessage: Sendable, Equatable {
    public var link: LinkID
    public var kind: LinkKind
    public var seq: UInt32
}

/// What happens to decks, in order: links that start and end, and the messages that arrive on them.
public enum RegistryEvent: Sendable {
    /// A link said `Hello` (the deck's data may have changed).
    case linkUp(deviceId: String, link: LinkID, hello: DPHello)
    /// A link of an established deck ended.
    case linkDown(deviceId: String, link: LinkID)
    case message(ReceivedMessage)
}

/// All links to all decks. Merges the links of one `device_id` into one `DeckDevice`, sends on the best live link
/// (USB, then Bluetooth, then Wi-Fi) and moves to the next when it dies.
///
/// Main-actor isolated: link events are small and rare (a ping every 5 s), the UI observes this object directly,
/// and transports do their I/O, framing and decryption on their own queues before handing over.
@MainActor
@Observable
public final class DeviceRegistry {
    /// Connected decks, sorted by device id.
    public private(set) var devices: [DeckDevice] = []

    /// What each connected deck's tiles show from this computer (`TileUpdate`, later fields over earlier ones), by
    /// "page/key". Forgotten when the deck forgets them: with a new layout, and when its last link ends.
    @ObservationIgnored public private(set) var tileValues: [String: [String: DPTileUpdate]] = [:]
    /// The pages each deck got from this computer since it connected. Forgotten when its last link ends.
    @ObservationIgnored public private(set) var sentPages: [String: [DPPage]] = [:]
    @ObservationIgnored private var stagedPages: [String: [DPPage]] = [:]
    /// Runs when `tileValues` changed for a deck.
    @ObservationIgnored public var onTileValues: ((String) -> Void)?

    /// Needed before the first `HelloAck` goes out; `adopt` refuses links until it is set.
    public var identity: HostIdentity?

    @ObservationIgnored public let clock: any LinkClock
    @ObservationIgnored public let timings: SessionTimings
    @ObservationIgnored private var links: [LinkID: Link] = [:]
    @ObservationIgnored private var nextLinkID: UInt64 = 1
    @ObservationIgnored private var subscribers: [UUID: AsyncStream<ReceivedMessage>.Continuation] = [:]
    @ObservationIgnored private var eventSubscribers: [UUID: AsyncStream<RegistryEvent>.Continuation] = [:]
    @ObservationIgnored private var tickTask: Task<Void, Never>?
    @ObservationIgnored private let autoTick: Bool
    @ObservationIgnored private var linkClosedHandlers: [LinkID: @MainActor (CloseReason) -> Void] = [:]
    @ObservationIgnored private var linkEstablishedHandlers: [LinkID: @MainActor () -> Void] = [:]

    private final class Link {
        let id: LinkID
        let channel: any LinkChannel
        var session: SessionMachine
        let adoptedAt: UInt64
        var consumer: Task<Void, Never>?
        /// Another computer is the deck's active one, so it refuses what comes on this link (D-073).
        var standby = false
        init(id: LinkID, channel: any LinkChannel, session: SessionMachine, adoptedAt: UInt64) {
            self.id = id
            self.channel = channel
            self.session = session
            self.adoptedAt = adoptedAt
        }
        var kind: LinkKind { channel.kind }
    }

    /// - Parameters:
    ///   - autoTick: run the session timers on their own. Tests with a `ManualLinkClock` turn it off and call `tick()`.
    public init(identity: HostIdentity? = nil, clock: any LinkClock = SystemLinkClock(),
                timings: SessionTimings = .standard, autoTick: Bool = true) {
        self.identity = identity
        self.clock = clock
        self.timings = timings
        self.autoTick = autoTick
    }

    // MARK: - Links

    /// Takes over a new transport connection and starts its session. Events from `events` are handled in order.
    /// `onEstablished` runs when the deck said Hello; `onClosed` runs once when the link ends, with the reason (the USB
    /// manager uses both to decide about the port).
    @discardableResult
    public func adopt(
        _ channel: any LinkChannel, events: AsyncStream<ChannelEvent>, opening: SessionOpening,
        onEstablished: (@MainActor () -> Void)? = nil,
        onClosed: (@MainActor (CloseReason) -> Void)? = nil
    ) -> LinkID? {
        guard let identity else {
            Log.registry.error("link \(channel.name, privacy: .public) refused: host identity not loaded yet")
            channel.close(.local)
            return nil
        }
        let id = LinkID(raw: nextLinkID)
        nextLinkID += 1
        let now = clock.now
        let link = Link(
            id: id, channel: channel,
            session: SessionMachine(opening: opening, identity: identity, timings: timings, now: now),
            adoptedAt: id.raw)
        links[id] = link
        if let onClosed { linkClosedHandlers[id] = onClosed }
        if let onEstablished { linkEstablishedHandlers[id] = onEstablished }
        Log.registry.info("\(id, privacy: .public) opened over \(channel.name, privacy: .public)")
        perform(link.session.start(now: now), on: link)
        link.consumer = Task { [weak self] in
            for await event in events {
                guard let self else { return }
                self.handle(event, from: id)
            }
        }
        scheduleTick()
        return id
    }

    /// Handles one transport event. Public for tests that drive links without streams.
    public func handle(_ event: ChannelEvent, from id: LinkID) {
        guard let link = links[id] else { return }
        switch event {
        case .envelope(let bytes):
            perform(link.session.receive(bytes, now: clock.now), on: link)
        case .log(let line):
            Log.deck.debug("\(link.channel.name, privacy: .public): \(line, privacy: .private)")
        case .closed(let reason):
            finish(link, reason: reason, closeChannel: false)
        }
        scheduleTick()
    }

    /// Runs the session timers of every link. Called on its own unless `autoTick` is off.
    public func tick() {
        let now = clock.now
        for link in links.values.sorted(by: { $0.adoptedAt < $1.adoptedAt }) {
            perform(link.session.tick(now: now), on: link)
        }
        scheduleTick()
    }

    /// Ends every link of one deck that uses one of `kinds` (for example its Wi-Fi link when its key is deleted).
    public func disconnect(deviceId: String, kinds: Set<LinkKind>, reason: CloseReason = .local) {
        for link in links.values where link.session.hello?.deviceID == deviceId && kinds.contains(link.kind) {
            finish(link, reason: reason, closeChannel: true)
        }
    }

    /// Ends every link (app quits).
    public func closeAll(reason: CloseReason = .local) {
        for link in links.values { finish(link, reason: reason, closeChannel: true) }
    }

    /// Ends one link.
    public func close(_ id: LinkID, reason: CloseReason) {
        if let link = links[id] { finish(link, reason: reason, closeChannel: true) }
    }

    /// Number of links, including those still waiting for `Hello` (for tests and diagnostics).
    public var linkCount: Int { links.count }

    public func isEstablished(_ id: LinkID) -> Bool {
        links[id]?.session.hello != nil
    }

    // MARK: - Sending and receiving

    /// Sends one message to a deck on its best live link among `allowed`. Each message goes out exactly once;
    /// if that link dies before the bytes left, the message is lost, never repeated on another link.
    /// - Returns: the kind of link it went out on.
    @discardableResult
    public func send(_ body: DPEnvelope.OneOf_Body, to deviceId: String,
                     over allowed: Set<LinkKind> = Set(LinkKind.allCases)) throws(LinkError) -> LinkKind {
        try sendTracked(body, to: deviceId, over: allowed).kind
    }

    /// Like `send`, and says which link and `seq` the message got.
    /// - Parameter expected: send only if this link is still the deck's best one (a transfer of several messages
    ///   must not continue on another link); otherwise throws `linkChanged` and sends nothing.
    @discardableResult
    public func sendTracked(_ body: DPEnvelope.OneOf_Body, to deviceId: String,
                            over allowed: Set<LinkKind> = Set(LinkKind.allCases),
                            on expected: LinkID? = nil) throws(LinkError) -> SentMessage {
        guard let link = bestLink(for: deviceId, among: allowed) else { throw .notConnected }
        if let expected, link.id != expected { throw .linkChanged }
        // Live values would only be refused one by one. They are remembered all the same.
        if link.standby, case .tileUpdate = body {
            remember(body, for: deviceId)
            return SentMessage(link: link.id, kind: link.kind, seq: 0)
        }
        let envelope = try link.session.outgoing(body)
        guard let bytes = try? envelope.serializedData(), bytes.count <= LinkLimits.maxEnvelopeSize else {
            throw .tooLarge
        }
        link.channel.send(bytes)
        remember(body, for: deviceId)
        return SentMessage(link: link.id, kind: link.kind, seq: envelope.seq)
    }

    private func remember(_ body: DPEnvelope.OneOf_Body, for deviceId: String) {
        switch body {
        case .layoutBegin:
            stagedPages[deviceId] = []
        case .layoutPage(let message):
            stagedPages[deviceId]?.append(message.page)
        case .layoutCommit:
            sentPages[deviceId] = stagedPages.removeValue(forKey: deviceId)
            forgetTileValues(of: deviceId)
        case .tileUpdate(let update) where !update.pageID.hasPrefix("@"):  // "@...": the deck's own panels
            let key = "\(update.pageID)/\(update.keyID)"
            var value = tileValues[deviceId]?[key] ?? update
            if update.hasLabel { value.label = update.label }
            if update.hasValueText { value.valueText = update.valueText }
            if update.hasProgress { value.progress = update.progress }
            if update.hasBgColor { value.bgColor = update.bgColor }
            if update.hasIconID { value.iconID = update.iconID }
            if update.hasToggleState { value.toggleState = update.toggleState }
            guard tileValues[deviceId]?[key] != value else { return }
            tileValues[deviceId, default: [:]][key] = value
            onTileValues?(deviceId)
        default:
            break
        }
    }

    private func forgetTileValues(of deviceId: String) {
        if tileValues.removeValue(forKey: deviceId) != nil { onTileValues?(deviceId) }
    }

    /// The link a message to this deck would go out on now.
    public func bestLinkID(for deviceId: String) -> LinkID? {
        bestLink(for: deviceId, among: Set(LinkKind.allCases))?.id
    }

    /// Messages from every deck (without Pongs), in the order they arrived. Each call returns an independent stream.
    public func messages() -> AsyncStream<ReceivedMessage> {
        let (stream, continuation) = AsyncStream.makeStream(of: ReceivedMessage.self)
        let key = UUID()
        subscribers[key] = continuation
        continuation.onTermination = { [weak self] _ in
            Task { @MainActor in self?.subscribers[key] = nil }
        }
        return stream
    }

    /// Links coming and going and the messages on them, in one ordered stream. Each call returns an independent stream.
    public func events() -> AsyncStream<RegistryEvent> {
        let (stream, continuation) = AsyncStream.makeStream(of: RegistryEvent.self)
        let key = UUID()
        eventSubscribers[key] = continuation
        continuation.onTermination = { [weak self] _ in
            Task { @MainActor in self?.eventSubscribers[key] = nil }
        }
        return stream
    }

    private func publish(_ event: RegistryEvent) {
        for continuation in eventSubscribers.values { continuation.yield(event) }
    }

    // MARK: - Internals

    private func perform(_ actions: [SessionMachine.Action], on link: Link) {
        for action in actions {
            guard links[link.id] != nil else { return }
            switch action {
            case .send(let envelope):
                guard let bytes = try? envelope.serializedData() else { continue }
                link.channel.send(bytes)
            case .established(let hello):
                established(link, hello: hello)
            case .deliver(let envelope):
                deliver(envelope, from: link)
            case .close(let reason):
                finish(link, reason: reason, closeChannel: true)
            }
        }
    }

    private func established(_ link: Link, hello: DPHello) {
        let deviceId = hello.deviceID
        Log.registry.info(
            "\(link.id, privacy: .public) is \(deviceId, privacy: .public) over \(link.channel.name, privacy: .public), protocol \(hello.protocolVersion)")
        // A newer link of the same kind replaces the older one (on Wi-Fi only after it authenticated, which it did).
        // Two links can say Hello in the other order: then the older one, which came late, goes.
        let others = links.values.filter {
            $0.id != link.id && $0.kind == link.kind && $0.session.hello?.deviceID == deviceId
        }
        if others.contains(where: { $0.adoptedAt > link.adoptedAt }) {
            finish(link, reason: .replaced, closeChannel: true)
            return
        }
        for other in others { finish(other, reason: .replaced, closeChannel: true) }
        rebuildDevices()
        publish(.linkUp(deviceId: deviceId, link: link.id, hello: hello))
        linkEstablishedHandlers.removeValue(forKey: link.id)?()
    }

    /// The firmware's text for this case (docs/LINK.md); the protocol has no code of its own for it.
    static let refusedByActiveComputer = "another computer is active on this deck"

    private func deliver(_ envelope: DPEnvelope, from link: Link) {
        guard let deviceId = link.session.hello?.deviceID else { return }
        if case .wifiStatus(let status) = envelope.body, let index = devices.firstIndex(where: { $0.id == deviceId }) {
            devices[index].wifiStatus = status
        }
        switch envelope.body {
        case .error(let error) where error.message == Self.refusedByActiveComputer: link.standby = true
        case .layoutState: link.standby = false  // the deck sends it to the computer that became active
        default: break
        }
        let message = ReceivedMessage(deviceId: deviceId, link: link.kind, linkID: link.id, envelope: envelope)
        // A Pong only matters for its `ack` (transfers follow `events()`); `messages()` carries the deck's messages.
        if case .pong = envelope.body {} else {
            for continuation in subscribers.values { continuation.yield(message) }
        }
        publish(.message(message))
    }

    private func finish(_ link: Link, reason: CloseReason, closeChannel: Bool) {
        guard links.removeValue(forKey: link.id) != nil else { return }
        let deviceId = link.session.hello?.deviceID
        link.session.markClosed(reason)
        link.consumer?.cancel()
        if closeChannel { link.channel.close(reason) }
        Log.registry.info("\(link.id, privacy: .public) closed: \(String(describing: reason), privacy: .public)")
        rebuildDevices()
        if let deviceId, !devices.contains(where: { $0.id == deviceId }) {
            forgetTileValues(of: deviceId)
            sentPages[deviceId] = nil
            stagedPages[deviceId] = nil
        }
        if let deviceId { publish(.linkDown(deviceId: deviceId, link: link.id)) }
        linkEstablishedHandlers[link.id] = nil
        linkClosedHandlers.removeValue(forKey: link.id)?(reason)
    }

    private func bestLink(for deviceId: String, among allowed: Set<LinkKind>) -> Link? {
        links.values
            .filter { $0.session.hello?.deviceID == deviceId && allowed.contains($0.kind) }
            .min { ($0.kind, $1.adoptedAt) < ($1.kind, $0.adoptedAt) }  // best kind, newest link
    }

    private func rebuildDevices() {
        var byDevice: [String: [Link]] = [:]
        for link in links.values {
            guard let hello = link.session.hello else { continue }
            byDevice[hello.deviceID, default: []].append(link)
        }
        let old = Dictionary(uniqueKeysWithValues: devices.map { ($0.id, $0) })
        let rebuilt = byDevice.map { deviceId, links -> DeckDevice in
            let sorted = links.sorted { ($0.kind, $1.adoptedAt) < ($1.kind, $0.adoptedAt) }
            let best = sorted[0]
            return DeckDevice(
                hello: best.session.hello!,
                links: sorted.map(\.kind),
                firmwareMismatch: !best.session.isCompatible,
                wifiStatus: old[deviceId]?.wifiStatus)
        }
        .sorted { $0.id < $1.id }
        if rebuilt != devices { devices = rebuilt }
    }

    private func scheduleTick() {
        guard autoTick else { return }
        tickTask?.cancel()
        let deadlines = links.values.compactMap(\.session.nextDeadline)
        guard let next = deadlines.min() else { return }
        let delay = max(.milliseconds(10), next - clock.now)
        tickTask = Task { [weak self] in
            try? await Task.sleep(for: delay)
            guard !Task.isCancelled else { return }
            self?.tick()
        }
    }
}
