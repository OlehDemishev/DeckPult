import DeckPultLink
import DeckPultProtocol
import Foundation
import SwiftProtobuf
import os

/// What the app keeps about one deck (docs/EDITOR.md, "App side"): its document, name, last `Hello` and sync fields.
public struct DeckRecord: Sendable, Equatable {
    public var deviceId: String
    /// Chosen by the user; nil = the default name.
    public var name: String?
    /// The latest `Hello` the deck sent.
    public var hello: DPHello?
    public var layout: LayoutDocument?
    /// The last revision known to be equal here and on the deck; 0 = none.
    public var syncedRevision: UInt32 = 0
    /// Saved with other content since the last successful send or pull.
    public var edited = false
    /// The user asked for a send that has not succeeded yet.
    public var sendRequested = false

    public init(deviceId: String, name: String? = nil, hello: DPHello? = nil, layout: LayoutDocument? = nil,
                syncedRevision: UInt32 = 0, edited: Bool = false, sendRequested: Bool = false) {
        self.deviceId = deviceId
        self.name = name
        self.hello = hello
        self.layout = layout
        self.syncedRevision = syncedRevision
        self.edited = edited
        self.sendRequested = sendRequested
    }

    static let format = 1

    func json() -> JSONValue {
        var object: [String: JSONValue] = [
            "format": .number(Double(Self.format)),
            "deviceId": .string(deviceId),
            "name": name.map(JSONValue.string) ?? .null,
            "layout": layout?.json() ?? .null,
            "syncedRevision": .number(Double(syncedRevision)),
            "edited": .bool(edited),
            "sendRequested": .bool(sendRequested),
        ]
        if let hello, let data = try? hello.jsonUTF8Data(), let value = try? JSONValue.parse(data) {
            object["hello"] = value
        } else {
            object["hello"] = .null
        }
        return .object(object)
    }

    init(json: JSONValue) throws(LayoutError) {
        guard json["format"]?.integer(Int.self) == Self.format else { throw LayoutError("unknown deck file format") }
        guard let deviceId = json["deviceId"]?.stringValue else { throw LayoutError("deviceId missing") }
        self.deviceId = deviceId
        switch json["name"] {
        case nil, .null: name = nil
        case .string(let value): name = value
        default: throw LayoutError("name is not a string")
        }
        switch json["hello"] {
        case nil, .null: hello = nil
        case let value?:
            do {
                var options = JSONDecodingOptions()
                options.ignoreUnknownFields = true
                hello = try DPHello(jsonUTF8Data: value.encoded(), options: options)
            } catch {
                throw LayoutError("hello is not a Hello")
            }
        }
        switch json["layout"] {
        case nil, .null: layout = nil
        case let value?: layout = try LayoutDocument(json: value)
        }
        guard let synced = json["syncedRevision"]?.integer(UInt32.self),
              let edited = json["edited"]?.boolValue, let sendRequested = json["sendRequested"]?.boolValue
        else { throw LayoutError("sync fields missing") }
        self.syncedRevision = synced
        self.edited = edited
        self.sendRequested = sendRequested
    }
}

/// The app's files (docs/EDITOR.md, "App side"): `decks/<device_id>.json` and `icons/<icon_id>.dpi` under one data
/// folder. Every write goes to a temporary file that is then renamed over the old one. A file that cannot be read is
/// renamed to `*.bad` and never overwritten. Ids are checked against their exact form before they become part of a path.
public final class DocumentStore {
    public enum StoreError: Error, Sendable, Equatable {
        /// The id does not have its exact form; nothing was touched.
        case badId
        /// Reading or writing failed (`detail` for logs).
        case io(String)
    }

    public let root: URL
    let decks: URL
    let icons: URL
    private let fileManager = FileManager.default
    static let log = Logger(subsystem: "org.deckpult.app", category: "layouts")

    /// `~/Library/Application Support/DeckPult`.
    public static func defaultRoot() -> URL {
        let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        return support.appending(path: "DeckPult", directoryHint: .isDirectory)
    }

    public init(root: URL) {
        self.root = root
        decks = root.appending(path: "decks", directoryHint: .isDirectory)
        icons = root.appending(path: "icons", directoryHint: .isDirectory)
    }

    private func ensureDirectories() throws(StoreError) {
        do {
            try fileManager.createDirectory(at: decks, withIntermediateDirectories: true)
            try fileManager.createDirectory(at: icons, withIntermediateDirectories: true)
        } catch {
            throw .io("cannot create \(root.path): \(error)")
        }
    }

    // MARK: - Decks

    private func deckURL(_ deviceId: String) throws(StoreError) -> URL {
        guard SessionMachine.isValidDeviceId(deviceId) else { throw .badId }
        return decks.appending(path: "\(deviceId).json", directoryHint: .notDirectory)
    }

    /// Reads every deck file. Unreadable files are renamed to `*.bad`; other files in the folder are left alone.
    public func loadDecks() -> [String: DeckRecord] {
        try? ensureDirectories()
        var result: [String: DeckRecord] = [:]
        let names = (try? fileManager.contentsOfDirectory(atPath: decks.path)) ?? []
        for name in names.sorted() where name.hasSuffix(".json") {
            let deviceId = String(name.dropLast(5))
            guard SessionMachine.isValidDeviceId(deviceId) else { continue }
            let url = decks.appending(path: name, directoryHint: .notDirectory)
            do {
                let record = try DeckRecord(json: try JSONValue.parse(Data(contentsOf: url)))
                guard record.deviceId == deviceId else { throw LayoutError("deviceId does not fit the file name") }
                result[deviceId] = record
            } catch {
                Self.log.error("cannot read deck file \(name, privacy: .public): \(String(describing: error), privacy: .public)")
                quarantine(url)
            }
        }
        return result
    }

    public func save(_ record: DeckRecord) throws(StoreError) {
        let url = try deckURL(record.deviceId)
        try ensureDirectories()
        try write(record.json().encoded(), to: url)
    }

    public func deleteDeck(_ deviceId: String) throws(StoreError) {
        let url = try deckURL(deviceId)
        do {
            if fileManager.fileExists(atPath: url.path) { try fileManager.removeItem(at: url) }
        } catch {
            throw .io("cannot delete \(url.lastPathComponent): \(error)")
        }
    }

    // MARK: - Icons

    private func iconURL(_ iconId: String) throws(StoreError) -> URL {
        guard IconFile.isUploadedId(iconId) else { throw .badId }
        return icons.appending(path: "\(iconId).dpi", directoryHint: .notDirectory)
    }

    /// Stores a valid icon file under its id (once: the id names the content) and returns the id.
    public func putIcon(_ data: Data) throws(StoreError) -> String {
        let id = IconFile.id(of: data)
        let url = try iconURL(id)
        if icon(id) != nil { return id }
        try ensureDirectories()
        try write(data, to: url)
        return id
    }

    /// The icon file, or nil if it is not stored. A stored file that does not fit its id is renamed to `*.bad`.
    public func icon(_ iconId: String) -> Data? {
        guard let url = try? iconURL(iconId), let data = try? Data(contentsOf: url) else { return nil }
        do throws(IconFile.Problem) {
            try IconFile.validate(data, id: iconId)
            return data
        } catch {
            Self.log.error("icon file \(iconId, privacy: .public) is damaged: \(String(describing: error), privacy: .public)")
            quarantine(url)
            return nil
        }
    }

    public func hasIcon(_ iconId: String) -> Bool { icon(iconId) != nil }

    /// Deletes stored icons that are not in `used` (at start: icons no document uses).
    public func deleteIcons(notIn used: Set<String>) {
        let names = (try? fileManager.contentsOfDirectory(atPath: icons.path)) ?? []
        for name in names where name.hasSuffix(".dpi") {
            let id = String(name.dropLast(4))
            guard IconFile.isUploadedId(id), !used.contains(id) else { continue }
            try? fileManager.removeItem(at: icons.appending(path: name, directoryHint: .notDirectory))
        }
    }

    /// Ids of all stored icon files (for tests and diagnostics).
    public func storedIconIds() -> Set<String> {
        let names = (try? fileManager.contentsOfDirectory(atPath: icons.path)) ?? []
        return Set(names.filter { $0.hasSuffix(".dpi") }.map { String($0.dropLast(4)) }.filter(IconFile.isUploadedId))
    }

    // MARK: - Files

    /// Writes to a temporary file in the same folder, then renames it over `url` (atomic on one volume).
    private func write(_ data: Data, to url: URL) throws(StoreError) {
        let temporary = url.deletingLastPathComponent()
            .appending(path: ".\(url.lastPathComponent).\(UUID().uuidString).tmp", directoryHint: .notDirectory)
        do {
            try data.write(to: temporary, options: [.withoutOverwriting])
            guard rename(temporary.path, url.path) == 0 else { throw POSIXError(POSIXErrorCode(rawValue: errno) ?? .EIO) }
        } catch {
            try? fileManager.removeItem(at: temporary)
            throw .io("cannot write \(url.lastPathComponent): \(error)")
        }
    }

    /// Renames an unreadable file to `<name>.bad` (or `<name>.<n>.bad` if that exists), so it is never overwritten.
    private func quarantine(_ url: URL) {
        let folder = url.deletingLastPathComponent()
        var target = folder.appending(path: url.lastPathComponent + ".bad", directoryHint: .notDirectory)
        var counter = 2
        while fileManager.fileExists(atPath: target.path) {
            target = folder.appending(path: "\(url.lastPathComponent).\(counter).bad", directoryHint: .notDirectory)
            counter += 1
        }
        if (try? fileManager.moveItem(at: url, to: target)) != nil {
            Self.log.error("renamed \(url.lastPathComponent, privacy: .public) to \(target.lastPathComponent, privacy: .public)")
        }
    }

    /// Removes temporary files left by an interrupted write.
    public func removeTemporaryFiles() {
        for folder in [decks, icons] {
            let names = (try? fileManager.contentsOfDirectory(atPath: folder.path)) ?? []
            for name in names where name.hasPrefix(".") && name.hasSuffix(".tmp") {
                try? fileManager.removeItem(at: folder.appending(path: name, directoryHint: .notDirectory))
            }
        }
    }
}
