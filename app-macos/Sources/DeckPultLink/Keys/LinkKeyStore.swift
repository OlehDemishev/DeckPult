import CryptoKit
import Foundation
import Security
import os

/// Where the Wi-Fi link keys (one per deck) and this installation's `host_id` live.
///
/// Calls may block (the Keychain can show a dialog), so the app only reaches a store through `LinkKeyVault`, which
/// runs them off the main actor. Tests use `InMemoryLinkKeyStore` and never touch the real Keychain.
public protocol LinkKeyStore: Sendable {
    func key(for deviceId: String) throws -> Data?
    func setKey(_ key: Data, for deviceId: String) throws
    func removeKey(for deviceId: String) throws
    /// Devices that have a key.
    func deviceIds() throws -> [String]
    /// The stored `host_id`, or nil if there is none yet.
    func storedHostId() throws -> String?
    func setHostId(_ hostId: String) throws
}

public enum LinkKeyStoreError: Error, Sendable, Equatable {
    case keychain(OSStatus)
    case badKey
}

/// Keys in memory, for tests.
public final class InMemoryLinkKeyStore: LinkKeyStore {
    private struct State {
        var keys: [String: Data] = [:]
        var hostId: String?
    }
    private let state: OSAllocatedUnfairLock<State>

    public init(keys: [String: Data] = [:], hostId: String? = nil) {
        state = OSAllocatedUnfairLock(initialState: State(keys: keys, hostId: hostId))
    }

    public func key(for deviceId: String) throws -> Data? { state.withLock { $0.keys[deviceId] } }
    public func setKey(_ key: Data, for deviceId: String) throws { state.withLock { $0.keys[deviceId] = key } }
    public func removeKey(for deviceId: String) throws { _ = state.withLock { $0.keys.removeValue(forKey: deviceId) } }
    public func deviceIds() throws -> [String] { state.withLock { $0.keys.keys.sorted() } }
    public func storedHostId() throws -> String? { state.withLock { $0.hostId } }
    public func setHostId(_ hostId: String) throws { state.withLock { $0.hostId = hostId } }
}

/// Link keys in the login Keychain: generic passwords, not synchronised, readable only after the first unlock on this
/// Mac. The `host_id` is no secret and lives in the app's preferences, so the Keychain is untouched until a deck is set
/// up for Wi-Fi.
public struct KeychainLinkKeyStore: LinkKeyStore {
    public static let keyService = "org.deckpult.link-key"
    private static let hostIdKey = "host-id"

    public init() {}

    public func key(for deviceId: String) throws -> Data? {
        try read(service: Self.keyService, account: deviceId)
    }

    public func setKey(_ key: Data, for deviceId: String) throws {
        try write(key, service: Self.keyService, account: deviceId, label: "DeckPult link key (\(deviceId))")
    }

    public func removeKey(for deviceId: String) throws {
        let status = SecItemDelete(baseQuery(service: Self.keyService, account: deviceId) as CFDictionary)
        guard status == errSecSuccess || status == errSecItemNotFound else { throw LinkKeyStoreError.keychain(status) }
    }

    public func deviceIds() throws -> [String] {
        var query = baseQuery(service: Self.keyService, account: nil)
        query[kSecReturnAttributes as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitAll
        var result: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecItemNotFound { return [] }
        guard status == errSecSuccess, let items = result as? [[String: Any]] else {
            throw LinkKeyStoreError.keychain(status)
        }
        return items.compactMap { $0[kSecAttrAccount as String] as? String }.sorted()
    }

    public func storedHostId() throws -> String? { UserDefaults.standard.string(forKey: Self.hostIdKey) }
    public func setHostId(_ hostId: String) throws { UserDefaults.standard.set(hostId, forKey: Self.hostIdKey) }

    private func baseQuery(service: String, account: String?) -> [String: Any] {
        var query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrSynchronizable as String: false,
        ]
        if let account { query[kSecAttrAccount as String] = account }
        return query
    }

    private func read(service: String, account: String) throws -> Data? {
        var query = baseQuery(service: service, account: account)
        query[kSecReturnData as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitOne
        var result: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecItemNotFound { return nil }
        guard status == errSecSuccess, let data = result as? Data else { throw LinkKeyStoreError.keychain(status) }
        return data
    }

    private func write(_ data: Data, service: String, account: String, label: String) throws {
        let query = baseQuery(service: service, account: account)
        let update: [String: Any] = [kSecValueData as String: data]
        var status = SecItemUpdate(query as CFDictionary, update as CFDictionary)
        if status == errSecItemNotFound {
            var add = query
            add[kSecValueData as String] = data
            add[kSecAttrLabel as String] = label
            add[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
            status = SecItemAdd(add as CFDictionary, nil)
        }
        guard status == errSecSuccess else { throw LinkKeyStoreError.keychain(status) }
    }
}

/// The app's only way to the key store: runs every call on its own executor, never on the main actor.
public actor LinkKeyVault {
    public static let keySize = 32
    private let store: any LinkKeyStore

    public init(store: any LinkKeyStore) {
        self.store = store
    }

    public func key(for deviceId: String) -> Data? {
        do {
            return try store.key(for: deviceId).flatMap { $0.count == Self.keySize ? $0 : nil }
        } catch {
            Log.keys.error("reading the link key of \(deviceId, privacy: .public) failed: \(String(describing: error), privacy: .public)")
            return nil
        }
    }

    /// Creates a random key for the deck, stores it (replacing an older one) and returns it.
    public func makeKey(for deviceId: String) throws -> Data {
        let key = SymmetricKey(size: .bits256).withUnsafeBytes { Data($0) }
        try store.setKey(key, for: deviceId)
        Log.keys.info("new link key stored for \(deviceId, privacy: .public)")
        return key
    }

    /// Stores a key that was made elsewhere (an invited web deck).
    func keep(_ key: Data, for deviceId: String) throws {
        try store.setKey(key, for: deviceId)
        Log.keys.info("link key stored for \(deviceId, privacy: .public)")
    }

    /// Puts back the key from before a set-up that failed, or deletes the new one if there was none.
    public func restore(_ previous: Data?, for deviceId: String) {
        do {
            if let previous { try store.setKey(previous, for: deviceId) } else { try store.removeKey(for: deviceId) }
        } catch {
            Log.keys.error("restoring the link key of \(deviceId, privacy: .public) failed: \(String(describing: error), privacy: .public)")
        }
    }

    public func removeKey(for deviceId: String) throws {
        try store.removeKey(for: deviceId)
        Log.keys.info("link key of \(deviceId, privacy: .public) deleted")
    }

    public func deviceIds() -> [String] {
        do {
            return try store.deviceIds()
        } catch {
            Log.keys.error("listing link keys failed: \(String(describing: error), privacy: .public)")
            return []
        }
    }

    /// The stored `host_id`, without creating one.
    public func existingHostId() -> String? {
        do {
            return try store.storedHostId().flatMap { $0.isEmpty ? nil : $0 }
        } catch {
            Log.keys.error("reading the host id failed: \(String(describing: error), privacy: .public)")
            return nil
        }
    }

    /// This installation's `host_id`, created (a random UUID) and stored on first use.
    public func hostId() throws -> String {
        if let existing = try store.storedHostId(), !existing.isEmpty { return existing }
        let created = UUID().uuidString.lowercased()
        try store.setHostId(created)
        Log.keys.info("created host id")
        return created
    }
}
