import Foundation
import Observation

/// Finds decks that the system is connected to over Bluetooth and opens the data link on them
/// (docs/LINK.md, "Bluetooth"):
///
/// - A deck that answered before is remembered. While the system does not list it, the app asks for it itself: a
///   pending connect, which the Bluetooth daemon completes when the deck advertises. macOS does not always reconnect a
///   paired deck on its own, for example after the deck was erased and written back (issue 91).
/// - The app never scans and never pairs: the user pairs the deck as a keyboard in System Settings and the system
///   connects it. The app asks for connected peripherals with the data service and starts its own use of that
///   connection. macOS has no connection events for peripherals the system connects (`registerForConnectionEvents` is
///   iOS only), so the manager asks again every `pollInterval`; that is a local call to the Bluetooth daemon, no radio.
/// - On a connected deck: discover the data service, subscribe to TX, then the host pings like on USB
///   (`SessionOpening.hostPings`).
/// - No `Hello` within the time limit: unsubscribe, let go of the connection, and try again after `noHelloRetry` (30 s),
///   or at once when the deck reconnects. The same applies when the data service is missing or the subscription fails.
/// - A deck that did answer and then fell silent is retried after `retry` while it stays connected.
/// - Letting go only ends this app's use of the connection; the system's connection and the keyboard stay.
/// - Bluetooth off, not allowed, unsupported or resetting: Bluetooth links end, nothing else is affected (USB and
///   Wi-Fi are separate transports). When it is on again the decks are found again.
///
/// Time-based decisions are made in `poll()`, against the registry's clock: tests drive them with a `ManualLinkClock`.
@MainActor
@Observable
public final class BluetoothManager {
    public struct Policy: Sendable {
        /// How often to ask the system for connected decks.
        public var pollInterval: Duration
        /// Connecting, discovering and subscribing together must finish within this, or the attempt counts as failed.
        public var setupTimeout: Duration
        /// Retry interval for a connected deck that answered before and then fell silent, or whose set-up timed out.
        public var retry: Duration
        /// Time between two attempts on a connected deck that gave no `Hello`; a reconnect is tried at once.
        public var noHelloRetry: Duration
        /// Delay before the fresh session after wake.
        public var reopenDelay: Duration

        public init(pollInterval: Duration = .seconds(3), setupTimeout: Duration = .seconds(10),
                    retry: Duration = .seconds(5), noHelloRetry: Duration = .seconds(30),
                    reopenDelay: Duration = .seconds(1)) {
            self.pollInterval = pollInterval
            self.setupTimeout = setupTimeout
            self.retry = retry
            self.noHelloRetry = noHelloRetry
            self.reopenDelay = reopenDelay
        }
    }

    public enum PeerState: Sendable, Equatable {
        /// Waiting for the retry time.
        case idle
        case connecting
        case discovering
        case subscribing
        /// Subscribed; the host pings and waits for `Hello`.
        case opening
        case linked
    }

    /// Whether Bluetooth can be used on this computer.
    public private(set) var availability: BluetoothAvailability = .unknown

    private struct Peer {
        var peer: any BluetoothPeer
        var state: PeerState = .idle
        /// When the current attempt started (setup timeout, 30 s spacing).
        var attemptStart: Duration = .zero
        var generation = 0
        var link: LinkID?
        var channel: BluetoothChannel?
        /// This app's own use of the connection is active (between `.connected` and `release`/`.disconnected`).
        var connectedLocally = false
        /// The deck sent `Hello` since it (re)connected.
        var answered = false
        /// The system lists the deck as connected.
        var present = true
        /// The current attempt is on a deck the system did not list.
        var pending = false
        /// Not before this time.
        var retryAt: Duration = .zero
    }

    @ObservationIgnored private let registry: DeviceRegistry
    @ObservationIgnored private let policy: Policy
    @ObservationIgnored private let makeCentral: @MainActor () -> (any BluetoothCentral)?
    @ObservationIgnored private let prepare: @MainActor () async -> Bool
    @ObservationIgnored private let autoPoll: Bool
    @ObservationIgnored private var central: (any BluetoothCentral)?
    @ObservationIgnored private var peers: [UUID: Peer] = [:]
    /// Decks that answered over Bluetooth, on this run or an earlier one.
    @ObservationIgnored private var known: Set<UUID>
    @ObservationIgnored private let knownChanged: @MainActor ([UUID]) -> Void
    /// Shared by all peers, so callbacks of a forgotten record never match a new record of the same peer.
    @ObservationIgnored private var nextGeneration = 0
    @ObservationIgnored private var pollTask: Task<Void, Never>?
    @ObservationIgnored private var started = false

    /// - Parameters:
    ///   - makeCentral: creates the system's central (CoreBluetooth); `nil` when Bluetooth must not be touched.
    ///     Called once, by `start`.
    ///   - prepare: runs before the first link is adopted while the registry has no host identity (creates it).
    ///   - autoPoll: ask the system every `pollInterval` on its own. Tests turn it off and call `poll()`.
    ///   - known: the decks remembered from earlier runs; `knownChanged` gets the list whenever it changes.
    public init(registry: DeviceRegistry, policy: Policy = .init(),
                known: [UUID] = [], knownChanged: @escaping @MainActor ([UUID]) -> Void = { _ in },
                prepare: @escaping @MainActor () async -> Bool = { true },
                autoPoll: Bool = true,
                makeCentral: @escaping @MainActor () -> (any BluetoothCentral)?) {
        self.registry = registry
        self.policy = policy
        self.known = Set(known)
        self.knownChanged = knownChanged
        self.prepare = prepare
        self.autoPoll = autoPoll
        self.makeCentral = makeCentral
    }

    /// Creates the central (this is when macOS may ask for Bluetooth permission) and starts following it.
    public func start() {
        guard !started else { return }
        started = true
        guard let central = makeCentral() else {
            availabilityChanged(.notConfigured)
            return
        }
        self.central = central
        central.onEvent = { [weak self] event in self?.handle(event) }
        availabilityChanged(central.availability)
    }

    /// Ends every Bluetooth link and lets go of every connection (app quits).
    public func stop() {
        pollTask?.cancel()
        pollTask = nil
        for id in Array(peers.keys) { letGo(id, closing: .local) }
        peers.removeAll()
    }

    /// After sleep the deck has usually dropped the session; start a fresh one.
    public func systemDidWake() {
        let now = registry.clock.now
        for id in Array(peers.keys) where peers[id]?.state != .idle {
            letGo(id, closing: .systemWake)
            peers[id]?.retryAt = now + policy.reopenDelay
        }
    }

    public func state(ofPeer id: UUID) -> PeerState? { peers[id]?.state }

    // MARK: - Polling

    /// Asks the system for connected decks and starts, retries or abandons attempts that are due.
    public func poll() {
        guard availability == .poweredOn, let central else { return }
        let now = registry.clock.now
        var listed = Set<UUID>()
        for peer in central.connectedPeers() {
            let id = peer.identifier
            listed.insert(id)
            guard var record = peers[id] else {
                Log.bluetooth.info("deck \(Self.shortName(id), privacy: .public) is connected to this Mac")
                peers[id] = Peer(peer: peer, retryAt: now)
                continue
            }
            if !record.present {
                // Seen gone, now back: the deck reconnected, so the retry time no longer applies.
                record.present = true
                record.retryAt = now
                record.answered = false
            }
            if record.state == .idle { record.peer = peer }
            peers[id] = record
        }
        let away = known.subtracting(listed)
        if !away.isEmpty {
            for peer in central.knownPeers(away.sorted { $0.uuidString < $1.uuidString }) {
                let id = peer.identifier
                if peers[id] == nil {
                    peers[id] = Peer(peer: peer, present: false, retryAt: now)
                } else if peers[id]?.state == .idle {
                    peers[id]?.peer = peer
                }
            }
        }
        for (id, record) in peers where !listed.contains(id) && record.state == .idle {
            if record.retryAt <= now && !known.contains(id) {
                peers[id] = nil  // gone, and nothing left to wait for
            } else {
                peers[id]?.present = false
            }
        }
        for id in peers.keys.sorted(by: { $0.uuidString < $1.uuidString }) {
            guard let record = peers[id] else { continue }
            switch record.state {
            case .idle:
                if record.present || known.contains(id), now >= record.retryAt { attempt(id, now: now) }
            case .connecting, .discovering, .subscribing:
                // A pending connect to a deck that is away waits as long as it takes.
                if record.state == .connecting, record.pending { break }
                if now - record.attemptStart >= policy.setupTimeout {
                    // Typical right after pairing starts: the system holds our requests until the user typed the code.
                    Log.bluetooth.notice("\(Self.shortName(id), privacy: .public): set-up timed out")
                    // Still unsubscribed at a deck the app asked for itself: most likely the system asks the user to
                    // pair. Asking again and again would bring that dialog back.
                    if record.state == .subscribing, record.pending { forget(id) }
                    giveUp(id)
                    peers[id]?.retryAt = now + policy.retry
                }
            case .opening, .linked:
                break
            }
        }
    }

    private func startPolling() {
        poll()
        guard autoPoll, pollTask == nil else { return }
        let interval = policy.pollInterval
        pollTask = Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(for: interval)
                guard !Task.isCancelled, let self else { return }
                self.poll()
            }
        }
    }

    // MARK: - Central events

    private func handle(_ event: BluetoothCentralEvent) {
        switch event {
        case .availabilityChanged(let availability):
            availabilityChanged(availability)
        case .connected(let id):
            guard var record = peers[id], record.state == .connecting else { return }
            record.connectedLocally = true
            record.state = .discovering
            record.attemptStart = registry.clock.now  // the set-up time limit counts from here
            peers[id] = record
            record.peer.discoverDataService()
        case .failedToConnect(let id):
            guard peers[id]?.state == .connecting else { return }
            Log.bluetooth.notice("\(Self.shortName(id), privacy: .public): cannot connect")
            giveUp(id)
        case .disconnected(let id):
            // A late answer to `release` while a new attempt is connecting is not about the new attempt.
            guard let record = peers[id], record.connectedLocally else { return }
            Log.bluetooth.info("\(Self.shortName(id), privacy: .public): disconnected")
            peers[id]?.connectedLocally = false
            if let link = record.link {
                record.channel?.transportEnded()
                registry.close(link, reason: .transportClosed)
            } else if record.state != .idle {
                giveUp(id)
            }
            // The deck went away; when it is listed again, that is a reconnect, tried at once.
            peers[id]?.present = false
            peers[id]?.answered = false
            if record.link != nil { peers[id]?.retryAt = registry.clock.now }
        }
    }

    private func availabilityChanged(_ new: BluetoothAvailability) {
        let old = availability
        availability = new
        if new != old { Log.bluetooth.notice("Bluetooth: \(String(describing: new), privacy: .public)") }
        guard new == .poweredOn else {
            pollTask?.cancel()
            pollTask = nil
            // CoreBluetooth invalidates every peripheral when it leaves the powered-on state; nothing to release.
            for id in Array(peers.keys) {
                peers[id]?.connectedLocally = false
                letGo(id, closing: .transportClosed)
            }
            peers.removeAll()
            return
        }
        startPolling()
    }

    // MARK: - Attempts

    private func attempt(_ id: UUID, now: Duration) {
        guard var record = peers[id], let central else { return }
        record.generation = newGeneration()
        record.state = .connecting
        record.pending = !record.present
        record.attemptStart = now
        record.link = nil
        record.channel = nil
        let generation = record.generation
        record.peer.onEvent = { [weak self] event in self?.peerEvent(event, from: id, generation: generation) }
        peers[id] = record
        Log.bluetooth.info("\(Self.shortName(id), privacy: .public): opening the data link")
        central.connect(record.peer)
    }

    private func peerEvent(_ event: BluetoothPeerEvent, from id: UUID, generation: Int) {
        guard let record = peers[id], record.generation == generation else { return }
        switch event {
        case .serviceReady:
            guard record.state == .discovering else { return }
            peers[id]?.state = .subscribing
            if registry.identity != nil {
                record.peer.setSubscribed(true)
            } else {
                Task { [weak self] in
                    let ready = await self?.prepare() ?? false
                    guard let self, let record = self.peers[id], record.generation == generation,
                          record.state == .subscribing else { return }
                    if ready { record.peer.setSubscribed(true) } else { self.giveUp(id) }
                }
            }
        case .serviceMissing:
            guard record.state == .discovering else { return }
            Log.bluetooth.notice("\(Self.shortName(id), privacy: .public): no usable data service")
            giveUp(id)
        case .subscribeFailed:
            guard record.state == .subscribing else { return }
            Log.bluetooth.notice("\(Self.shortName(id), privacy: .public): cannot subscribe to the data service")
            // Not paired any more (the user removed it, or refused to pair): stop asking for it.
            if record.pending { forget(id) }
            giveUp(id)
        case .subscription(true):
            guard record.state == .subscribing else { return }
            adopt(id, generation: generation)
        case .subscription(false):
            // docs/LINK.md: the transport is gone when the host unsubscribes. Our own unsubscribe comes after the
            // link ended, so only an unexpected one matters here.
            if let link = record.link {
                record.channel?.transportEnded()
                registry.close(link, reason: .transportClosed)
            }
        case .received(let bytes):
            record.channel?.received(bytes)
        case .readyToSend:
            record.channel?.readyToSend()
        case .serviceInvalidated:
            if let link = record.link {
                record.channel?.transportEnded()
                registry.close(link, reason: .transportClosed)
            } else if record.state != .idle {
                giveUp(id)
            }
        }
    }

    private func adopt(_ id: UUID, generation: Int) {
        guard let record = peers[id] else { return }
        let (channel, events) = BluetoothChannel.make(peer: record.peer, name: Self.shortName(id))
        peers[id]?.channel = channel
        peers[id]?.state = .opening
        let link = registry.adopt(
            channel, events: events, opening: .hostPings,
            onEstablished: { [weak self] in self?.linkEstablished(id, generation: generation) },
            onClosed: { [weak self] reason in self?.linkClosed(id, generation: generation, reason: reason) })
        guard peers[id]?.generation == generation else { return }  // closed while adopting
        if let link {
            peers[id]?.link = link
        } else {
            giveUp(id)
        }
    }

    private func linkEstablished(_ id: UUID, generation: Int) {
        guard peers[id]?.generation == generation else { return }
        peers[id]?.answered = true
        peers[id]?.state = .linked
        if known.insert(id).inserted { saveKnown() }
    }

    private func linkClosed(_ id: UUID, generation: Int, reason: CloseReason) {
        guard let record = peers[id], record.generation == generation else { return }
        let now = registry.clock.now
        peers[id]?.link = nil
        peers[id]?.channel = nil
        release(id)
        peers[id]?.state = .idle
        switch reason {
        case .noHello:
            Log.bluetooth.notice("no Hello from \(Self.shortName(id), privacy: .public); trying again in 30 s or when it reconnects")
            peers[id]?.retryAt = record.attemptStart + policy.noHelloRetry
        case .idle, .transportClosed:
            peers[id]?.retryAt = now + policy.retry
        case .systemWake:
            peers[id]?.retryAt = now + policy.reopenDelay
        case .protocolViolation, .replaced, .local:
            peers[id]?.retryAt = record.attemptStart + policy.noHelloRetry
        }
    }

    /// The attempt failed before a link existed.
    private func giveUp(_ id: UUID) {
        guard let record = peers[id] else { return }
        peers[id]?.generation = newGeneration()
        if let channel = record.channel { channel.close(.local) }
        release(id)
        peers[id]?.state = .idle
        peers[id]?.link = nil
        peers[id]?.channel = nil
        peers[id]?.retryAt = record.attemptStart + policy.noHelloRetry
    }

    /// Ends the link or attempt on one peer for `reason` (stop, wake, Bluetooth off).
    private func letGo(_ id: UUID, closing reason: CloseReason) {
        guard let record = peers[id] else { return }
        if let link = record.link {
            registry.close(link, reason: reason)  // runs `linkClosed`, which releases
        } else if record.state != .idle {
            peers[id]?.generation = newGeneration()
            release(id)
            peers[id]?.state = .idle
            peers[id]?.channel = nil
        }
    }

    /// Ends this app's own use of the connection (never the system's).
    private func release(_ id: UUID) {
        guard let record = peers[id], record.connectedLocally || record.state == .connecting else { return }
        peers[id]?.connectedLocally = false
        record.peer.onEvent = nil
        if availability == .poweredOn { central?.release(record.peer) }
    }

    private func forget(_ id: UUID) {
        if known.remove(id) != nil { saveKnown() }
    }

    private func saveKnown() {
        knownChanged(known.sorted { $0.uuidString < $1.uuidString })
    }

    private func newGeneration() -> Int {
        nextGeneration += 1
        return nextGeneration
    }

    static func shortName(_ id: UUID) -> String {
        "ble-" + id.uuidString.prefix(8).lowercased()
    }
}
