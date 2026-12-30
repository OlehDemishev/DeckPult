import CoreBluetooth
import Foundation

/// `BluetoothCentral` on CoreBluetooth. All callbacks run on the main queue.
///
/// Creating it creates a `CBCentralManager`, which is when macOS asks the user for Bluetooth permission. macOS ends a
/// process that uses CoreBluetooth while the app it is attributed to has no `NSBluetoothAlwaysUsageDescription`
/// (see `ProcessResponsibility`), so `makeIfConfigured()` creates nothing then (tests, a build without the embedded
/// Info.plist, or a process still attributed to its terminal).
@MainActor
public final class CoreBluetoothCentral: NSObject, BluetoothCentral {
    public static let usageDescriptionKey = "NSBluetoothAlwaysUsageDescription"

    /// The running executable carries a Bluetooth usage description (for `swift run`: the Info.plist section that
    /// Package.swift links into it).
    public static var hasUsageDescription: Bool {
        Bundle.main.object(forInfoDictionaryKey: usageDescriptionKey) is String
    }

    /// CoreBluetooth can be used without the system ending the process.
    public static var isConfigured: Bool {
        hasUsageDescription && ProcessResponsibility.privacyChecksUseOwnInfoPlist
    }

    /// A central, or `nil` when touching CoreBluetooth would end the process.
    public static func makeIfConfigured() -> CoreBluetoothCentral? {
        guard hasUsageDescription else {
            Log.bluetooth.error("no \(usageDescriptionKey, privacy: .public) in Info.plist; Bluetooth stays off")
            return nil
        }
        guard ProcessResponsibility.privacyChecksUseOwnInfoPlist else {
            Log.bluetooth.error("macOS attributes this process to the app that started it; Bluetooth stays off")
            return nil
        }
        return CoreBluetoothCentral()
    }

    public private(set) var availability: BluetoothAvailability = .unknown
    public var onEvent: (@MainActor (BluetoothCentralEvent) -> Void)?

    private var manager: CBCentralManager?
    private var peers: [UUID: CoreBluetoothPeer] = [:]

    private override init() {
        super.init()
        // No "turn on Bluetooth" alert from the system: Bluetooth is optional for DeckPult.
        manager = CBCentralManager(delegate: self, queue: .main,
                                   options: [CBCentralManagerOptionShowPowerAlertKey: false])
    }

    public func connectedPeers() -> [any BluetoothPeer] {
        guard let manager, manager.state == .poweredOn else { return [] }
        let found = manager.retrieveConnectedPeripherals(withServices: [CBUUID(nsuuid: BluetoothDataService.service)])
        return found.map(peer(for:))
    }

    public func knownPeers(_ identifiers: [UUID]) -> [any BluetoothPeer] {
        guard let manager, manager.state == .poweredOn else { return [] }
        return manager.retrievePeripherals(withIdentifiers: identifiers).map(peer(for:))
    }

    private func peer(for peripheral: CBPeripheral) -> CoreBluetoothPeer {
        if let known = peers[peripheral.identifier], known.peripheral === peripheral { return known }
        let peer = CoreBluetoothPeer(peripheral)
        peers[peripheral.identifier] = peer
        return peer
    }

    public func connect(_ peer: any BluetoothPeer) {
        guard let manager, manager.state == .poweredOn, let peer = peer as? CoreBluetoothPeer else { return }
        manager.connect(peer.peripheral, options: nil)
    }

    public func release(_ peer: any BluetoothPeer) {
        guard let manager, manager.state == .poweredOn, let peer = peer as? CoreBluetoothPeer else { return }
        // Ends only this app's use: the system keeps its own connection for the keyboard.
        manager.cancelPeripheralConnection(peer.peripheral)
    }

    fileprivate func stateChanged(_ state: CBManagerState) {
        let new: BluetoothAvailability = switch state {
        case .poweredOn: .poweredOn
        case .poweredOff: .poweredOff
        case .unauthorized: .unauthorized
        case .unsupported: .unsupported
        case .resetting: .resetting
        case .unknown: .unknown
        @unknown default: .unknown
        }
        // Peripherals are invalid once the central leaves the powered-on state.
        if new != .poweredOn { peers.removeAll() }
        availability = new
        onEvent?(.availabilityChanged(new))
    }
}

extension CoreBluetoothCentral: CBCentralManagerDelegate {
    public nonisolated func centralManagerDidUpdateState(_ central: CBCentralManager) {
        let state = central.state
        MainActor.assumeIsolated { stateChanged(state) }
    }

    public nonisolated func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        let id = peripheral.identifier
        MainActor.assumeIsolated { onEvent?(.connected(id)) }
    }

    public nonisolated func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral,
                                           error: (any Error)?) {
        let id = peripheral.identifier
        MainActor.assumeIsolated { onEvent?(.failedToConnect(id)) }
    }

    public nonisolated func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral,
                                           error: (any Error)?) {
        let id = peripheral.identifier
        MainActor.assumeIsolated { onEvent?(.disconnected(id)) }
    }
}

/// `BluetoothPeer` on a `CBPeripheral`. Its delegate callbacks run on the central's (main) queue.
@MainActor
final class CoreBluetoothPeer: NSObject, BluetoothPeer {
    let peripheral: CBPeripheral
    var onEvent: (@MainActor (BluetoothPeerEvent) -> Void)?
    private var rx: CBCharacteristic?
    private var tx: CBCharacteristic?

    private static let serviceUUID = CBUUID(nsuuid: BluetoothDataService.service)
    private static let rxUUID = CBUUID(nsuuid: BluetoothDataService.rx)
    private static let txUUID = CBUUID(nsuuid: BluetoothDataService.tx)

    init(_ peripheral: CBPeripheral) {
        self.peripheral = peripheral
        super.init()
        peripheral.delegate = self
    }

    var identifier: UUID { peripheral.identifier }
    var canSendWriteWithoutResponse: Bool { peripheral.canSendWriteWithoutResponse }
    var maximumWriteLength: Int { peripheral.maximumWriteValueLength(for: .withoutResponse) }

    func discoverDataService() {
        rx = nil
        tx = nil
        peripheral.discoverServices([Self.serviceUUID])
    }

    func setSubscribed(_ subscribed: Bool) {
        guard let tx, peripheral.state == .connected else {
            if subscribed { onEvent?(.subscribeFailed) }
            return
        }
        peripheral.setNotifyValue(subscribed, for: tx)
    }

    func write(_ piece: Data) {
        guard let rx else { return }
        peripheral.writeValue(piece, for: rx, type: .withoutResponse)
    }

    fileprivate func servicesDiscovered(failed: Bool) {
        guard !failed, let service = peripheral.services?.first(where: { $0.uuid == Self.serviceUUID }) else {
            return emit(.serviceMissing)
        }
        peripheral.discoverCharacteristics([Self.rxUUID, Self.txUUID], for: service)
    }

    fileprivate func characteristicsDiscovered(for service: CBService, failed: Bool) {
        guard service.uuid == Self.serviceUUID else { return }
        let characteristics = failed ? [] : service.characteristics ?? []
        let rx = characteristics.first { $0.uuid == Self.rxUUID && $0.properties.contains(.writeWithoutResponse) }
        let tx = characteristics.first { $0.uuid == Self.txUUID && $0.properties.contains(.notify) }
        guard let rx, let tx else { return emit(.serviceMissing) }
        self.rx = rx
        self.tx = tx
        emit(.serviceReady)
    }

    fileprivate func emit(_ event: BluetoothPeerEvent) {
        onEvent?(event)
    }

    fileprivate func isTX(_ characteristic: CBCharacteristic) -> Bool {
        characteristic.uuid == Self.txUUID
    }

    fileprivate func servicesInvalidated(_ services: [CBService]) {
        guard services.contains(where: { $0.uuid == Self.serviceUUID }) else { return }
        rx = nil
        tx = nil
        emit(.serviceInvalidated)
    }
}

extension CoreBluetoothPeer: CBPeripheralDelegate {
    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: (any Error)?) {
        let failed = error != nil
        MainActor.assumeIsolated { servicesDiscovered(failed: failed) }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService,
                                error: (any Error)?) {
        let failed = error != nil
        nonisolated(unsafe) let service = service
        MainActor.assumeIsolated { characteristicsDiscovered(for: service, failed: failed) }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateNotificationStateFor characteristic: CBCharacteristic,
                                error: (any Error)?) {
        let failed = error != nil
        let notifying = characteristic.isNotifying
        nonisolated(unsafe) let characteristic = characteristic
        MainActor.assumeIsolated {
            guard isTX(characteristic) else { return }
            if failed {
                if !notifying { emit(.subscribeFailed) }
            } else {
                emit(.subscription(notifying))
            }
        }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic,
                                error: (any Error)?) {
        guard error == nil, let value = characteristic.value else { return }
        nonisolated(unsafe) let characteristic = characteristic
        MainActor.assumeIsolated {
            guard isTX(characteristic) else { return }
            emit(.received(value))
        }
    }

    nonisolated func peripheralIsReady(toSendWriteWithoutResponse peripheral: CBPeripheral) {
        MainActor.assumeIsolated { emit(.readyToSend) }
    }

    nonisolated func peripheral(_ peripheral: CBPeripheral, didModifyServices invalidatedServices: [CBService]) {
        nonisolated(unsafe) let services = invalidatedServices
        MainActor.assumeIsolated { servicesInvalidated(services) }
    }
}
