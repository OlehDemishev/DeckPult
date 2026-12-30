import Foundation
import Observation
import SystemConfiguration

/// Wires the link layer together for the app: key vault, device registry, USB ports, Bluetooth, Wi-Fi server.
@MainActor
@Observable
public final class LinkCoordinator {
    public let registry: DeviceRegistry
    public let wifi: WifiService
    @ObservationIgnored public let vault: LinkKeyVault
    @ObservationIgnored private var usb: USBManager!
    @ObservationIgnored private var bluetoothManager: BluetoothManager!
    @ObservationIgnored private let monitor = USBSerialMonitor()
    @ObservationIgnored private let appVersion: String
    @ObservationIgnored private var started = false
    @ObservationIgnored private let boards: Bool

    private static let lastPortKey = "wifi.lastPort"
    private static let bluetoothDecksKey = "bluetooth.decks"
    /// Developer setting: one extra serial path (for example the pseudo terminal of the virtual deck) opened like an
    /// Espressif USB port, in addition to the real ones.
    public static let serialPathVariable = "DECKPULT_SERIAL_PATH"
    /// IORegistry entry IDs are never this large.
    static let extraPortID = UInt64.max

    /// - Parameter boards: false leaves USB and Bluetooth alone; only decks on Wi-Fi connect then.
    public init(store: any LinkKeyStore = KeychainLinkKeyStore(), defaults: UserDefaults = .standard,
                webDeck: WebDeckFiles? = nil, boards: Bool = true,
                appVersion: String = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String
                    ?? "0.0.0-dev") {
        let vault = LinkKeyVault(store: store)
        let registry = DeviceRegistry()
        self.vault = vault
        self.registry = registry
        self.appVersion = appVersion
        self.boards = boards
        // 47800, then the port used last time (decks may still know it), then any free port.
        let lastPort = UInt16(clamping: defaults.integer(forKey: Self.lastPortKey))
        var ports: [UInt16] = [WifiServer.defaultPort]
        if lastPort != 0, lastPort != WifiServer.defaultPort { ports.append(lastPort) }
        ports.append(0)
        self.wifi = WifiService(
            vault: vault, registry: registry, configuration: .init(ports: ports, webDeck: webDeck),
            portChanged: { port in defaults.set(Int(port), forKey: Self.lastPortKey) })
        self.usb = USBManager(registry: registry, opener: { [weak self] path in
            // The host id is created (and stored) only when a deck is about to need it.
            guard await self?.ensureIdentity() == true else { return .failure(.failed(errno: EPERM)) }
            return await USBManager.openSerialPort(path)
        })
        self.bluetoothManager = BluetoothManager(
            registry: registry,
            known: (defaults.stringArray(forKey: Self.bluetoothDecksKey) ?? []).compactMap(UUID.init(uuidString:)),
            knownChanged: { ids in defaults.set(ids.map(\.uuidString), forKey: Self.bluetoothDecksKey) },
            prepare: { [weak self] in await self?.ensureIdentity() == true },
            makeCentral: { CoreBluetoothCentral.makeIfConfigured() })
    }

    /// Whether Bluetooth can be used (off, not allowed, ...). Bluetooth problems never affect USB or Wi-Fi.
    public var bluetoothAvailability: BluetoothAvailability { bluetoothManager.availability }

    /// Starts watching USB ports and Bluetooth decks, and the Wi-Fi server if any deck has a key.
    /// Starting Bluetooth is when macOS may ask for Bluetooth permission; the setup guide explains it first and then calls
    /// `startBluetooth`.
    public func start(bluetooth: Bool = true) async {
        guard !started else { return }
        started = true
        if let hostId = await vault.existingHostId() { setIdentity(hostId) }
        guard boards else { return await wifi.refresh() }
        usb.run(monitor.events())
        if let path = ProcessInfo.processInfo.environment[Self.serialPathVariable], !path.isEmpty {
            Log.usb.notice("developer setting \(Self.serialPathVariable, privacy: .public): also opening \(path, privacy: .public)")
            usb.portAppeared(id: Self.extraPortID, path: path)
        }
        if bluetooth { startBluetooth() }
        await wifi.refresh()
    }

    /// A second call changes nothing.
    public func startBluetooth() { bluetoothManager.start() }

    /// A new web deck for a tablet or phone (`WifiService.invite`).
    public func inviteWebDeck() async throws(WifiService.SetupError) -> WebDeckInvitation {
        guard await ensureIdentity() else { throw .noListener }
        return try await wifi.invite()
    }

    /// Ends every link (app quits).
    public func stop() {
        usb.stop()
        bluetoothManager.stop()
        wifi.stop()
        registry.closeAll()
    }

    /// For a flashing tool (`USBManager.hold`).
    public func holdUSB() { usb.hold() }
    public func releaseUSB() { usb.release() }
    public func hasDeck(onPath path: String) -> Bool { usb.hasDeck(onPath: path) }

    public func systemDidWake() {
        usb.systemDidWake()
        bluetoothManager.systemDidWake()
    }

    private func ensureIdentity() async -> Bool {
        if registry.identity != nil { return true }
        do {
            setIdentity(try await vault.hostId())
            return true
        } catch {
            Log.keys.error("cannot create the host id: \(String(describing: error), privacy: .public)")
            return false
        }
    }

    private func setIdentity(_ hostId: String) {
        registry.identity = HostIdentity(hostId: hostId, hostName: Self.computerName(), appVersion: appVersion)
    }

    /// The name shown in System Settings > Sharing (does not block, unlike `Host.current()`).
    static func computerName() -> String {
        (SCDynamicStoreCopyComputerName(nil, nil) as String?) ?? "Mac"
    }
}
