import Foundation

/// Decides which Espressif serial ports to open and when (docs/LINK.md, "Which ports the app opens"):
///
/// - A new port is opened and a session started (the host pings first).
/// - No valid `Hello` within the time limit: the port is closed and left alone until it is plugged in again (other
///   ESP32 projects use the same vendor ID, and flashing tools need the port).
/// - A busy port (someone else holds it) is retried every 5 s.
/// - A port on which a deck did answer and then fell silent (or the Mac woke from sleep) is retried every 5 s with a
///   fresh session, until it answers again or is unplugged.
@MainActor
public final class USBManager {
    public struct Policy: Sendable {
        /// Retry interval for busy ports and for ports whose deck fell silent.
        public var retry: Duration
        /// Delay before the fresh session after wake.
        public var reopenDelay: Duration
        public init(retry: Duration = .seconds(5), reopenDelay: Duration = .seconds(1)) {
            self.retry = retry
            self.reopenDelay = reopenDelay
        }
    }

    public typealias Opener = @Sendable (String) async -> OpenResult
    public typealias OpenResult = Result<OpenPort, SerialChannel.OpenError>
    /// A struct, not a tuple, on purpose: debug builds of Swift 6.3 (Xcode 26.4 to 26.6) miscompile an async closure that
    /// returns `Result<(any LinkChannel, AsyncStream<ChannelEvent>), _>`, and the app crashes when a port is opened.
    public struct OpenPort: Sendable {
        public var channel: any LinkChannel
        public var events: AsyncStream<ChannelEvent>
    }

    public enum PortState: Sendable, Equatable {
        case opening
        case linked
        case busy
        /// The deck answered before and fell silent; the port is retried.
        case waitingToReopen
        case leftAlone
    }

    private struct Port {
        var path: String
        var state: PortState
        var link: LinkID?
        var task: Task<Void, Never>?
        var generation = 0
        /// A deck sent Hello on this port since it was plugged in.
        var answered = false
    }

    private let registry: DeviceRegistry
    private let policy: Policy
    private let opener: Opener
    private var ports: [UInt64: Port] = [:]
    private var monitorTask: Task<Void, Never>?
    /// While a board is being flashed: no port is opened, only links that exist go on.
    private var held = false

    public init(registry: DeviceRegistry, policy: Policy = .init(),
                opener: @escaping Opener = { path in await USBManager.openSerialPort(path) }) {
        self.registry = registry
        self.policy = policy
        self.opener = opener
    }

    /// The default opener: a real serial port.
    public nonisolated static func openSerialPort(_ path: String) async -> OpenResult {
        await SerialChannel.open(path: path).map { OpenPort(channel: $0.0, events: $0.1) }
    }

    /// Follows the monitor's events until `stop`.
    public func run(_ events: AsyncStream<USBSerialMonitor.Event>) {
        monitorTask?.cancel()
        monitorTask = Task { [weak self] in
            for await event in events {
                guard let self else { return }
                switch event {
                case .appeared(let id, let path): self.portAppeared(id: id, path: path)
                case .disappeared(let id): self.portDisappeared(id: id)
                }
            }
        }
    }

    public func stop() {
        monitorTask?.cancel()
        monitorTask = nil
        for id in ports.keys { portDisappeared(id: id) }
    }

    public func state(ofPort id: UInt64) -> PortState? { ports[id]?.state }

    public func portAppeared(id: UInt64, path: String) {
        guard ports[id] == nil else { return }
        Log.usb.info("Espressif port \(path, privacy: .public) appeared")
        ports[id] = Port(path: path, state: .opening)
        open(id)
    }

    public func portDisappeared(id: UInt64) {
        guard let port = ports.removeValue(forKey: id) else { return }
        Log.usb.info("port \(port.path, privacy: .public) gone")
        port.task?.cancel()
        if let link = port.link { registry.close(link, reason: .transportClosed) }
    }

    /// After sleep the deck has usually dropped the session; start a fresh one on every linked port.
    public func systemDidWake() {
        for (id, port) in ports where port.state == .linked {
            if let link = port.link { registry.close(link, reason: .systemWake) }
            if ports[id]?.state == .linked { schedule(id, after: policy.reopenDelay, state: .waitingToReopen) }
        }
    }

    /// Whether a deck answered on this port since it was plugged in.
    public func hasDeck(onPath path: String) -> Bool { ports.values.contains { $0.path == path && $0.answered } }

    /// Lets go of every port without a deck and opens none until `release`: a flashing tool needs them, also when the
    /// board restarts and its port comes back.
    public func hold() {
        guard !held else { return }
        held = true
        for (id, port) in ports where port.state != .linked {
            ports[id]?.generation += 1
            port.task?.cancel()
            ports[id]?.state = .leftAlone
            ports[id]?.link = nil
            if let link = port.link { registry.close(link, reason: .local) }
        }
    }

    /// Tries every port without a deck again.
    public func release() {
        guard held else { return }
        held = false
        for (id, port) in ports where port.state != .linked { open(id) }
    }

    // MARK: - Internals

    private func open(_ id: UInt64) {
        guard var port = ports[id] else { return }
        guard !held else {
            ports[id]?.state = .leftAlone
            return
        }
        port.generation += 1
        port.state = .opening
        port.link = nil
        let generation = port.generation
        let path = port.path
        port.task = Task { [weak self, opener] in
            let result = await opener(path)
            self?.opened(id, generation: generation, result)
        }
        ports[id] = port
    }

    private func opened(_ id: UInt64, generation: Int,
                        _ result: OpenResult) {
        guard let port = ports[id], port.generation == generation else {
            if case .success(let port) = result { port.channel.close(.local) }
            return
        }
        switch result {
        case .success(let opened):
            let link = registry.adopt(
                opened.channel, events: opened.events, opening: .hostPings,
                onEstablished: { [weak self] in self?.linkEstablished(id, generation: generation) },
                onClosed: { [weak self] reason in self?.linkClosed(id, generation: generation, reason: reason) })
            guard ports[id]?.generation == generation else { return }  // closed while adopting
            ports[id]?.link = link
            ports[id]?.state = link == nil ? .leftAlone : .opening
        case .failure(.busy):
            Log.usb.notice("\(port.path, privacy: .public) is busy, retrying")
            schedule(id, after: policy.retry, state: .busy)
        case .failure(.failed(let code)):
            Log.usb.error("cannot open \(port.path, privacy: .public): errno \(code)")
            ports[id]?.state = .leftAlone
        }
    }

    private func linkEstablished(_ id: UInt64, generation: Int) {
        guard ports[id]?.generation == generation else { return }
        ports[id]?.answered = true
        ports[id]?.state = .linked
    }

    private func linkClosed(_ id: UInt64, generation: Int, reason: CloseReason) {
        guard let port = ports[id], port.generation == generation else { return }
        ports[id]?.link = nil
        switch reason {
        case .noHello where !port.answered:
            Log.usb.notice("no Hello on \(port.path, privacy: .public); leaving the port alone until it is plugged in again")
            ports[id]?.state = .leftAlone
        case .noHello, .idle, .transportClosed:
            schedule(id, after: policy.retry, state: .waitingToReopen)
        case .systemWake:
            schedule(id, after: policy.reopenDelay, state: .waitingToReopen)
        case .protocolViolation, .replaced, .local:
            ports[id]?.state = .leftAlone
        }
    }

    private func schedule(_ id: UInt64, after delay: Duration, state: PortState) {
        guard var port = ports[id] else { return }
        port.generation += 1
        let generation = port.generation
        port.state = state
        port.link = nil
        port.task?.cancel()
        port.task = Task { [weak self] in
            try? await Task.sleep(for: delay)
            guard !Task.isCancelled, let self, self.ports[id]?.generation == generation else { return }
            self.open(id)
        }
        ports[id] = port
    }
}
