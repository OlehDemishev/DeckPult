import Foundation
import Security
import os

/// Where plugin settings live: mail passwords, tokens and device keys are among them.
///
/// Calls may block (the Keychain can show a dialog), so the hub only reaches a store through `PluginSettingsVault`.
/// Tests use `InMemoryPluginSettingsStore` and never touch the real Keychain.
public protocol PluginSettingsStore: Sendable {
    func pluginIds() throws -> [String]
    func settings(for pluginId: String) throws -> Data?
    func setSettings(_ data: Data, for pluginId: String) throws
}

public struct PluginSettingsStoreError: Error, Sendable, Equatable {
    public var status: OSStatus
}

public final class InMemoryPluginSettingsStore: PluginSettingsStore {
    private let items: OSAllocatedUnfairLock<[String: Data]>

    public init(_ items: [String: Data] = [:]) { self.items = OSAllocatedUnfairLock(initialState: items) }

    public func pluginIds() throws -> [String] { items.withLock { $0.keys.sorted() } }
    public func settings(for pluginId: String) throws -> Data? { items.withLock { $0[pluginId] } }
    public func setSettings(_ data: Data, for pluginId: String) throws { items.withLock { $0[pluginId] = data } }
}

/// One generic password per plugin in the login Keychain, holding all its settings as JSON. Not synchronised, readable
/// only after the first unlock on this Mac (like the link keys, `KeychainLinkKeyStore`).
public struct KeychainPluginSettingsStore: PluginSettingsStore {
    public static let defaultService = "org.deckpult.plugin-settings"
    private let service: String

    public init(service: String = defaultService) { self.service = service }

    public func pluginIds() throws -> [String] {
        var query = query(nil)
        query[kSecReturnAttributes as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitAll
        var result: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecItemNotFound { return [] }
        guard status == errSecSuccess, let items = result as? [[String: Any]] else {
            throw PluginSettingsStoreError(status: status)
        }
        return items.compactMap { $0[kSecAttrAccount as String] as? String }.sorted()
    }

    public func settings(for pluginId: String) throws -> Data? {
        var query = query(pluginId)
        query[kSecReturnData as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitOne
        var result: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        if status == errSecItemNotFound { return nil }
        guard status == errSecSuccess, let data = result as? Data else { throw PluginSettingsStoreError(status: status) }
        return data
    }

    public func setSettings(_ data: Data, for pluginId: String) throws {
        let query = query(pluginId)
        var status = SecItemUpdate(query as CFDictionary, [kSecValueData as String: data] as CFDictionary)
        if status == errSecItemNotFound {
            var item = query
            item[kSecValueData as String] = data
            item[kSecAttrLabel as String] = "DeckPult plugin settings (\(pluginId))"
            item[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
            status = SecItemAdd(item as CFDictionary, nil)
        }
        guard status == errSecSuccess else { throw PluginSettingsStoreError(status: status) }
    }

    private func query(_ account: String?) -> [String: Any] {
        var query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrSynchronizable as String: false,
        ]
        if let account { query[kSecAttrAccount as String] = account }
        return query
    }
}

/// The hub's only way to the store: runs every call off the main actor, one after the other.
actor PluginSettingsVault {
    private let store: any PluginSettingsStore
    private static let log = Logger(subsystem: "org.deckpult.app", category: "plugins")

    init(store: any PluginSettingsStore) { self.store = store }

    /// Reads all settings. Settings in plain files from before they moved to the Keychain (`<folder>/<pluginId>.json`)
    /// are taken over first; a file goes away only when its content is safely stored.
    func load(movingFrom folder: URL) -> [String: [String: JSONValue]] {
        moveFiles(from: folder)
        var all: [String: [String: JSONValue]] = [:]
        do {
            for id in try store.pluginIds() where PluginHub.isValidPluginId(id) {
                if let data = try store.settings(for: id) { all[id] = (try? JSONValue.parse(data))?.objectValue }
            }
        } catch {
            Self.log.error("reading plugin settings failed: \(String(describing: error), privacy: .public)")
        }
        return all
    }

    func save(_ settings: [String: JSONValue], for pluginId: String) throws {
        try store.setSettings(JSONValue.object(settings).encoded(), for: pluginId)
    }

    private func moveFiles(from folder: URL) {
        let files = FileManager.default
        for name in (try? files.contentsOfDirectory(atPath: folder.path)) ?? [] where name.hasSuffix(".json") {
            let id = String(name.dropLast(5))
            let url = folder.appending(path: name, directoryHint: .notDirectory)
            guard PluginHub.isValidPluginId(id), let data = try? Data(contentsOf: url),
                  (try? JSONValue.parse(data))?.objectValue != nil
            else { continue }
            do {
                if try store.settings(for: id) == nil { try store.setSettings(data, for: id) }
                try files.removeItem(at: url)
                Self.log.info("settings of \(id, privacy: .public) moved to the Keychain")
            } catch {
                Self.log.error("moving settings of \(id, privacy: .public) failed: \(String(describing: error), privacy: .public)")
            }
        }
    }
}
