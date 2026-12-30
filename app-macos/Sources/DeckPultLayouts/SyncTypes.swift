import DeckPultLink
import DeckPultProtocol
import Foundation

/// The sync state the editor shows (docs/EDITOR.md, `Sync`).
public enum SyncState: String, Sendable, Equatable {
    case none, draft, pending, sending, pulling, synced, conflict, failed
}

/// Why the last send or pull failed.
public enum SyncFailure: String, Sendable, Equatable {
    case link
    case rejected
    case storageFull = "storage_full"
    case timeout
}

public struct SyncStatus: Sendable, Equatable {
    public var state: SyncState
    /// 0...1 while sending or pulling.
    public var progress: Double?
    public var error: SyncFailure?

    public init(_ state: SyncState, progress: Double? = nil, error: SyncFailure? = nil) {
        self.state = state
        self.progress = progress
        self.error = error
    }

    public func json() -> JSONValue {
        [
            "state": .string(state.rawValue),
            "progress": progress.map(JSONValue.number) ?? .null,
            "error": error.map { .string($0.rawValue) } ?? .null,
        ]
    }
}

/// A deck the app knows, connected or not (docs/EDITOR.md, `Device`).
public struct KnownDeck: Sendable, Equatable, Identifiable {
    public var id: String { deviceId }
    public var deviceId: String
    /// The name to show: the user's, or the default one.
    public var name: String
    /// The user's name, nil = default.
    public var customName: String?
    /// The latest `Hello` (from the live link, else the stored one).
    public var hello: DPHello?
    public var connected: Bool
    /// The best live link.
    public var link: LinkKind?
    public var firmwareMismatch: Bool
    public var sync: SyncStatus

    /// A tablet or phone (D-090).
    public var isWebDeck: Bool { hello?.boardID == WebDeckInvitation.boardId }

    public func json() -> JSONValue {
        let link: JSONValue = switch self.link {
        case .usb: "usb"
        case .bluetooth: "bluetooth"
        case .wifi: "wifi"
        case nil: .null
        }
        let hello = hello ?? DPHello()
        return [
            "deviceId": .string(deviceId),
            "name": .string(name),
            "boardId": .string(hello.boardID),
            "width": .number(Double(hello.width)),
            "height": .number(Double(hello.height)),
            "shape": hello.shape == .round ? "round" : "rect",
            "usbHid": .bool(hello.capabilities.usbHid),
            "ble": .bool(hello.capabilities.ble),
            "wifi": .bool(hello.capabilities.wifi),
            "connected": .bool(connected),
            "link": link,
            "firmwareVersion": .string(hello.firmwareVersion),
            "firmwareMismatch": .bool(firmwareMismatch),
            "sync": sync.json(),
        ]
    }
}

/// What the sync engine tells the editor bridge and the menu.
public enum LayoutEvent: Sendable, Equatable {
    /// The list of known decks or their data changed (not only their sync state).
    case devicesChanged
    /// A pull replaced the document.
    case layoutChanged(deviceId: String, layout: LayoutDocument)
    case syncChanged(deviceId: String, sync: SyncStatus)
}

/// Errors of the engine's API; the bridge maps them to its error codes.
public enum SyncError: Error, Sendable, Equatable {
    case notFound
    case busy(String)
    case invalidLayout(String)
    case invalidIcon(String)
    case storage(String)
}

/// Which side wins a conflict.
public enum ConflictSide: String, Sendable {
    case computer, deck
}

public struct SyncTimings: Sendable, Equatable {
    /// A pull without an answer this long fails; a send step without its acknowledgement this long fails too
    /// (the link's idle timeout normally ends it first).
    public var answerTimeout: Duration

    public init(answerTimeout: Duration) { self.answerTimeout = answerTimeout }
    public static let standard = SyncTimings(answerTimeout: .seconds(15))
}
