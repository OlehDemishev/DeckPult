import Foundation

/// The data link over one deck's Bluetooth connection (docs/LINK.md, "Bluetooth"): the frames of the USB section on
/// two byte streams, RX (host -> deck, write without response) and TX (deck -> host, notifications).
///
/// - Outgoing frames are cut into pieces of at most `maximumWriteLength` bytes and written only while the system can
///   take them (`canSendWriteWithoutResponse`); the rest waits for `readyToSend`. Pieces are never dropped. Unsent
///   output above `maxPendingOutput` means the deck stopped reading, and the link is closed, as on USB.
/// - Incoming notifications go to the same `SerialFrameDecoder` as USB bytes. Anything that is not a valid frame
///   (for example the rest of a frame that lost a piece) is ignored: no log text travels over Bluetooth.
///
/// Lives on the main actor, like CoreBluetooth's callbacks (the central runs on the main queue). `send` and `close`
/// may be called from any thread; calls from the main thread take effect at once.
@MainActor
public final class BluetoothChannel: LinkChannel {
    public nonisolated let kind = LinkKind.bluetooth
    public nonisolated let name: String

    /// Unsent output above this means the deck stopped reading; the link is closed.
    static let maxPendingOutput = 256 * 1024

    private let peer: any BluetoothPeer
    /// Bytes not yet written; `pendingStart` of them are already gone (avoids moving the buffer for every piece).
    private var pending = Data()
    private var pendingStart = 0
    private var decoder = SerialFrameDecoder()
    private var continuation: AsyncStream<ChannelEvent>.Continuation?
    private var closed = false

    /// - Returns: the channel and its event stream, for `DeviceRegistry.adopt`.
    public static func make(peer: any BluetoothPeer, name: String) -> (BluetoothChannel, AsyncStream<ChannelEvent>) {
        let (stream, continuation) = AsyncStream.makeStream(of: ChannelEvent.self)
        return (BluetoothChannel(peer: peer, name: name, continuation: continuation), stream)
    }

    private init(peer: any BluetoothPeer, name: String, continuation: AsyncStream<ChannelEvent>.Continuation) {
        self.peer = peer
        self.name = name
        self.continuation = continuation
    }

    var pendingOutput: Int { pending.count - pendingStart }
    var isClosed: Bool { closed }

    // MARK: LinkChannel

    public nonisolated func send(_ envelope: Data) {
        let frame = SerialFrame.encode(envelope)
        onMain { $0.enqueue(frame) }
    }

    public nonisolated func close(_ reason: CloseReason) {
        onMain { $0.finish(reason, unsubscribe: true) }
    }

    // MARK: From the manager (peer events)

    /// One notification from TX.
    func received(_ bytes: Data) {
        guard !closed else { return }
        for case .envelope(let envelope) in decoder.feed(bytes) {
            continuation?.yield(.envelope(envelope))
        }
    }

    /// The system can take more writes.
    func readyToSend() {
        pump()
    }

    /// The connection or the data service is gone: nothing can be unsubscribed any more.
    func transportEnded() {
        finish(.transportClosed, unsubscribe: false)
    }

    // MARK: Internals

    private nonisolated func onMain(_ body: @escaping @MainActor (BluetoothChannel) -> Void) {
        if Thread.isMainThread {
            MainActor.assumeIsolated { body(self) }
        } else {
            // FIFO, so the order of `send` calls from one thread is kept.
            DispatchQueue.main.async { MainActor.assumeIsolated { body(self) } }
        }
    }

    private func enqueue(_ frame: Data) {
        guard !closed else { return }
        if pendingStart > 0, pendingStart == pending.count {
            pending.removeAll(keepingCapacity: true)
            pendingStart = 0
        }
        pending.append(frame)
        if pendingOutput > Self.maxPendingOutput {
            Log.bluetooth.error("\(self.name, privacy: .public): deck stopped reading")
            return finish(.transportClosed, unsubscribe: true)
        }
        pump()
    }

    private func pump() {
        guard !closed else { return }
        let limit = max(1, peer.maximumWriteLength)
        while pendingStart < pending.count, peer.canSendWriteWithoutResponse {
            let end = min(pending.count, pendingStart + limit)
            peer.write(pending.subdata(in: pending.startIndex + pendingStart..<pending.startIndex + end))
            pendingStart = end
        }
        if pendingStart == pending.count {
            pending.removeAll(keepingCapacity: pending.count <= 4096)
            pendingStart = 0
        } else if pendingStart >= 64 * 1024 {
            pending.removeFirst(pendingStart)
            pendingStart = 0
        }
    }

    private func finish(_ reason: CloseReason, unsubscribe: Bool) {
        guard !closed else { return }
        closed = true
        pending = Data()
        pendingStart = 0
        if unsubscribe { peer.setSubscribed(false) }
        continuation?.yield(.closed(reason))
        continuation?.finish()
        continuation = nil
    }
}
