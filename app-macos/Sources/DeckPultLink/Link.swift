import Foundation
import os

/// The kinds of link a deck can have to this computer, best first (docs/LINK.md: USB, then Bluetooth, then Wi-Fi).
public enum LinkKind: Int, Sendable, Hashable, Comparable, CaseIterable {
    case usb = 0
    /// The deck's own GATT data service on its keyboard connection (`BluetoothChannel`). Provisional until risk test R1.
    case bluetooth = 1
    case wifi = 2

    public static func < (lhs: LinkKind, rhs: LinkKind) -> Bool { lhs.rawValue < rhs.rawValue }

    /// i18n key of the link's name.
    public var stringKey: String {
        switch self {
        case .usb: "link.usb"
        case .bluetooth: "link.bluetooth"
        case .wifi: "link.wifi"
        }
    }
}

/// Size limits from docs/LINK.md.
public enum LinkLimits {
    /// An encoded `Envelope` is at most this long; longer ones are dropped without being buffered.
    public static let maxEnvelopeSize = 33_024
    /// CRC-32 after the envelope in a USB frame.
    static let crcSize = 4
    /// AES-GCM tag after the envelope in a Wi-Fi packet.
    static let tagSize = 16
    /// Longest Wi-Fi packet (one WebSocket message).
    public static let maxWifiPacket = maxEnvelopeSize + tagSize
    /// Longest COBS-encoded USB frame body (envelope + CRC, plus one code byte per 254 bytes and one more).
    static let maxCOBSPiece = (maxEnvelopeSize + crcSize) + (maxEnvelopeSize + crcSize) / 254 + 1
}

/// Why a link ended. Transports use it to decide what to do with the port or connection.
public enum CloseReason: Sendable, Equatable {
    /// USB: no valid `Hello` within the time limit; the port is left alone until it is plugged in again.
    case noHello
    /// Nothing valid received for the idle timeout.
    case idle
    /// The deck broke the protocol (for example a second `Hello` with another device id).
    case protocolViolation
    /// A newer link of the same kind replaced this one.
    case replaced
    /// The other side or the operating system closed the link (unplugged, connection reset, read error, Bluetooth off).
    case transportClosed
    /// The computer woke from sleep; USB ports and Bluetooth links are reopened with a fresh session.
    case systemWake
    /// This app ended the link (quit, Wi-Fi turned off, key deleted).
    case local
}

/// What a transport reports to the registry, in order.
public enum ChannelEvent: Sendable {
    /// One encoded `Envelope` (already unframed / decrypted).
    case envelope(Data)
    /// Plain-text log output of the deck (USB only; Bluetooth carries no log text).
    case log(String)
    /// The transport is gone; no more events follow.
    case closed(CloseReason)
}

/// One transport-level connection to a deck: a USB serial port, a Bluetooth GATT link, a Wi-Fi WebSocket.
///
/// Implementations must be safe to call from any thread, never block the caller, keep the order of `send` calls,
/// and report everything they receive as `ChannelEvent`s on the stream they hand to `DeviceRegistry.adopt`.
public protocol LinkChannel: AnyObject, Sendable {
    var kind: LinkKind { get }
    /// Short name for logs and debugging (never contains secrets), e.g. "cu.usbmodem1101".
    var name: String { get }
    /// Queues one encoded `Envelope`. Silently dropped once the channel is closed.
    func send(_ envelope: Data)
    /// Ends the channel. Idempotent. The channel reports `.closed` on its event stream afterwards.
    func close(_ reason: CloseReason)
}

/// Monotonic time for sessions. Injectable so that tests control time.
public protocol LinkClock: Sendable {
    /// Time since an arbitrary fixed origin.
    var now: Duration { get }
}

/// The system's suspending clock: it stops while the Mac sleeps, so a link gets its full idle timeout after wake
/// instead of being declared dead because of the time spent asleep.
public struct SystemLinkClock: LinkClock {
    private let origin = SuspendingClock.now
    public init() {}
    public var now: Duration { SuspendingClock.now - origin }
}

/// A clock that only moves when told to. For tests.
public final class ManualLinkClock: LinkClock {
    private let state = OSAllocatedUnfairLock(initialState: Duration.zero)
    public init(_ start: Duration = .zero) { state.withLock { $0 = start } }
    public var now: Duration { state.withLock { $0 } }
    public func advance(by delta: Duration) { state.withLock { $0 += delta } }
}

/// Loggers. Never log keys, passwords or message contents; message kinds and device ids are fine.
enum Log {
    static let subsystem = "org.deckpult.app"
    static let session = Logger(subsystem: subsystem, category: "session")
    static let registry = Logger(subsystem: subsystem, category: "registry")
    static let usb = Logger(subsystem: subsystem, category: "usb")
    static let bluetooth = Logger(subsystem: subsystem, category: "bluetooth")
    static let wifi = Logger(subsystem: subsystem, category: "wifi")
    static let keys = Logger(subsystem: subsystem, category: "keys")
    static let deck = Logger(subsystem: subsystem, category: "deck-log")
}
