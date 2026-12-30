import Foundation

/// The deck's Bluetooth data service (docs/LINK.md, "Bluetooth").
public enum BluetoothDataService {
    /// Primary, not advertised; next to the HID service on the keyboard's connection.
    public static let service = UUID(uuidString: "321d0001-f23a-4a49-81aa-393886b936f1")!
    /// Host -> deck: write, write without response.
    public static let rx = UUID(uuidString: "321d0002-f23a-4a49-81aa-393886b936f1")!
    /// Deck -> host: notify.
    public static let tx = UUID(uuidString: "321d0003-f23a-4a49-81aa-393886b936f1")!
}

/// Whether this computer's Bluetooth can be used.
public enum BluetoothAvailability: Sendable, Equatable {
    /// Not known yet (CoreBluetooth reports its state shortly after start).
    case unknown
    /// The Bluetooth stack restarts; links are gone and come back when it is on again.
    case resetting
    /// This Mac has no Bluetooth LE.
    case unsupported
    /// The user did not allow this app to use Bluetooth (System Settings > Privacy & Security > Bluetooth).
    case unauthorized
    case poweredOff
    case poweredOn
    /// The app has no `NSBluetoothAlwaysUsageDescription`, so CoreBluetooth is never touched: macOS ends a process that
    /// uses it without one.
    case notConfigured
}

/// What the central side of the system reports.
public enum BluetoothCentralEvent: Sendable, Equatable {
    case availabilityChanged(BluetoothAvailability)
    /// This app's own use of a peer's connection started (`connect` succeeded).
    case connected(UUID)
    case failedToConnect(UUID)
    /// This app's own use of a peer's connection ended: the deck went away, or `release` took effect.
    case disconnected(UUID)
}

/// What one peer (a deck's GATT connection) reports.
public enum BluetoothPeerEvent: Sendable, Equatable {
    /// The data service with RX (write without response) and TX (notify) was found.
    case serviceReady
    /// Discovery failed, or the peer has no usable data service.
    case serviceMissing
    /// Notifications on TX were turned on (`true`) or off (`false`).
    case subscription(Bool)
    /// Turning notifications on failed (for example the link is not encrypted with this computer's pairing).
    case subscribeFailed
    /// One notification from TX: a piece of the byte stream, of any size.
    case received(Data)
    /// The system can take more writes without response.
    case readyToSend
    /// The peer changed its services and the data service is no longer valid.
    case serviceInvalidated
}

/// The parts of a Bluetooth LE peripheral (CoreBluetooth's `CBPeripheral`) that the data link uses.
/// Behind a protocol so that the manager and channel are tested with fakes: tests never create a `CBCentralManager`.
@MainActor
public protocol BluetoothPeer: AnyObject {
    var identifier: UUID { get }
    /// Receives this peer's events, on the main actor.
    var onEvent: (@MainActor (BluetoothPeerEvent) -> Void)? { get set }
    /// The system can queue another write without response now.
    var canSendWriteWithoutResponse: Bool { get }
    /// Longest write without response (ATT MTU - 3).
    var maximumWriteLength: Int { get }
    /// Finds the data service and its RX and TX characteristics; answers with `.serviceReady` or `.serviceMissing`.
    func discoverDataService()
    /// Turns notifications on TX on or off; answers with `.subscription` or `.subscribeFailed`.
    func setSubscribed(_ subscribed: Bool)
    /// Writes one piece to RX without response. Call only while `canSendWriteWithoutResponse`.
    func write(_ piece: Data)
}

/// The parts of CoreBluetooth's `CBCentralManager` that the data link uses.
@MainActor
public protocol BluetoothCentral: AnyObject {
    var availability: BluetoothAvailability { get }
    /// Receives the central's events, on the main actor.
    var onEvent: (@MainActor (BluetoothCentralEvent) -> Void)? { get set }
    /// Peers the system is connected to that have the data service. Never scans; cheap (asks the local Bluetooth daemon).
    func connectedPeers() -> [any BluetoothPeer]
    /// The peers for identifiers this computer has seen before, connected or not. Never scans.
    func knownPeers(_ identifiers: [UUID]) -> [any BluetoothPeer]
    /// Starts this app's own use of a connection the system already has. For a peer that is not connected the request
    /// stays pending until it advertises or until `release`.
    func connect(_ peer: any BluetoothPeer)
    /// Ends this app's own use of the connection. The system's connection (the deck's keyboard) stays.
    func release(_ peer: any BluetoothPeer)
}
