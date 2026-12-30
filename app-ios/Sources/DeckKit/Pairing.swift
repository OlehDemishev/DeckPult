import Foundation
import Security

/// Which computer this deck belongs to, and its key. It comes from the QR code DeckPult shows on the computer (D-091).
public struct Pairing: Codable, Equatable, Sendable {
    public var deviceId: String
    /// 32 bytes. Never logged.
    public var key: Data
    public var host: String
    public var port: UInt16
    /// `HelloAck.host_id`, known after the first connection: finds the computer again when its address has changed.
    public var hostId: String?

    public init(deviceId: String, key: Data, host: String, port: UInt16, hostId: String? = nil) {
        self.deviceId = deviceId
        self.key = key
        self.host = host
        self.port = port
        self.hostId = hostId
    }

    /// Reads "http://<host>:<port>/#<device id>.<key in base64url>". Nil for any other code.
    public init?(code: String) {
        guard let url = URLComponents(string: code), url.scheme == "http", let host = url.host, !host.isEmpty,
              let port = url.port.flatMap(UInt16.init(exactly:)), let fragment = url.fragment
        else { return nil }
        let parts = fragment.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 2, parts[0].wholeMatch(of: /dp-[0-9a-f]{12}/) != nil,
              let key = Data(base64Encoded: parts[1].replacing("-", with: "+").replacing("_", with: "/") + "="), key.count == 32
        else { return nil }
        self.init(deviceId: String(parts[0]), key: key, host: host.trimmingCharacters(in: ["[", "]"]), port: port)
    }
}

public protocol PairingStore: AnyObject {
    func load() -> Pairing?
    /// Nil forgets it.
    func save(_ pairing: Pairing?)
}

/// In this device's keychain, not in backups of other devices.
public final class KeychainPairingStore: PairingStore {
    private let query: [CFString: Any] = [
        kSecClass: kSecClassGenericPassword, kSecAttrService: "org.deckpult.deck", kSecAttrAccount: "computer",
    ]

    public init() {}

    public func load() -> Pairing? {
        var found: CFTypeRef?
        guard SecItemCopyMatching(query.merging([kSecReturnData: true]) { $1 } as CFDictionary, &found) == errSecSuccess,
              let data = found as? Data
        else { return nil }
        return try? JSONDecoder().decode(Pairing.self, from: data)
    }

    public func save(_ pairing: Pairing?) {
        SecItemDelete(query as CFDictionary)
        guard let pairing, let data = try? JSONEncoder().encode(pairing) else { return }
        SecItemAdd(query.merging([kSecValueData: data,
                                  kSecAttrAccessible: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly]) { $1 } as CFDictionary, nil)
    }
}

public final class MemoryPairingStore: PairingStore {
    public var pairing: Pairing?
    public init(_ pairing: Pairing? = nil) { self.pairing = pairing }
    public func load() -> Pairing? { pairing }
    public func save(_ pairing: Pairing?) { self.pairing = pairing }
}
