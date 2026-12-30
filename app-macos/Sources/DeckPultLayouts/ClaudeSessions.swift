import Foundation

/// Which session of Claude's app belongs to which Claude Code session: the app keeps a small file per session. The
/// format is not documented; what cannot be read counts as unknown. Only the two ids are used.
final class ClaudeSessions {
    private struct Entry { var changed: Date; var codeId: String? }

    private let root: URL
    private var entries: [String: Entry] = [:]
    private var scanned: ContinuousClock.Instant?

    init(root: URL = .applicationSupportDirectory.appending(path: "Claude/claude-code-sessions", directoryHint: .isDirectory)) {
        self.root = root
    }

    /// "local_<uuid>" at the end of a page's address.
    static func appId(inAddress address: String) -> String? {
        guard let url = URL(string: address), url.scheme == "https", url.host() == "claude.ai",
              let last = url.pathComponents.last, isAppId(last) else { return nil }
        return last
    }

    static func isAppId(_ id: String) -> Bool { id.wholeMatch(of: /local_[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}/) != nil }

    /// The Claude Code session of an app session, as its file says now.
    func codeId(of appId: String) -> String? {
        guard Self.isAppId(appId) else { return nil }
        let files = folders().map { $0.appending(path: "\(appId).json", directoryHint: .notDirectory) }
            .filter { FileManager.default.fileExists(atPath: $0.path) }
        guard files.count == 1 else { return nil }
        return read(files[0], appId)
    }

    /// The app session of a Claude Code session; nil if there is none or more than one.
    func appId(of codeId: String) -> String? {
        func known() -> [String] { entries.filter { $0.value.codeId == codeId }.map(\.key) }
        // New sessions come rarely: look through the folder at most every ten seconds.
        if known().isEmpty, scanned.map({ .now - $0 > .seconds(10) }) ?? true {
            scanned = .now
            for folder in folders() {
                for file in (try? FileManager.default.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil)) ?? [] {
                    let id = file.deletingPathExtension().lastPathComponent
                    if file.pathExtension == "json", Self.isAppId(id) { _ = read(file, id) }
                }
            }
        }
        let ids = known()
        guard ids.count == 1, self.codeId(of: ids[0]) == codeId else { return nil }
        return ids[0]
    }

    private func folders() -> [URL] {
        func inside(_ url: URL) -> [URL] {
            ((try? FileManager.default.contentsOfDirectory(at: url, includingPropertiesForKeys: nil)) ?? []).filter(\.hasDirectoryPath)
        }
        return inside(root).flatMap(inside)
    }

    private func read(_ file: URL, _ id: String) -> String? {
        let changed = (try? FileManager.default.attributesOfItem(atPath: file.path)[.modificationDate]) as? Date ?? .distantPast
        if let entry = entries[id], entry.changed == changed { return entry.codeId }
        struct Session: Decodable { var sessionId: String?; var cliSessionId: String? }
        let session = (try? Data(contentsOf: file)).flatMap { try? JSONDecoder().decode(Session.self, from: $0) }
        let codeId = session?.sessionId == id ? session?.cliSessionId : nil
        entries[id] = Entry(changed: changed, codeId: codeId)
        return codeId
    }
}
