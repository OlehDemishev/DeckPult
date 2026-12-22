import Foundation

/// Settings of the app itself (not of a deck), in `<data folder>/app-settings.json`. A file that cannot be read gives
/// the defaults: these are conveniences, nothing depends on them.
public struct AppPreferences: Codable, Equatable, Sendable {
    /// What the menu bar icon shows.
    public enum MenuBarIcon: String, Codable, CaseIterable, Sendable {
        /// Whether a deck is connected, and an orange dot while a plugin waits on the user (a Claude Code request).
        case status
        /// Whether a deck is connected; no dot.
        case connection
        /// No icon, except while a plugin waits on the user. Opening DeckPult again opens Settings.
        case hidden
    }

    public static let fileName = "app-settings.json"
    private static let format = 1

    /// A catalog language ("en", "de", "uk"); nil follows macOS.
    public var language: String?
    public var menuBarIcon: MenuBarIcon
    /// Claude's questions on the decks. It reads Claude's window while a question waits, so it is off until switched on.
    public var claudeQuestions: Bool

    public init(language: String? = nil, menuBarIcon: MenuBarIcon = .status, claudeQuestions: Bool = false) {
        self.language = language
        self.menuBarIcon = menuBarIcon
        self.claudeQuestions = claudeQuestions
    }

    /// The order to pick the app's language in: the chosen one first, then macOS's.
    public func preferredLanguages(system: [String]) -> [String] {
        language.map { [$0] + system } ?? system
    }

    public static func load(from root: URL) -> AppPreferences {
        guard let data = try? Data(contentsOf: root.appending(path: fileName, directoryHint: .notDirectory)),
              let file = try? JSONDecoder().decode(File.self, from: data), file.format == format
        else { return AppPreferences() }
        let language = file.language.flatMap { $0.range(of: #"^[a-z]{2,3}$"#, options: .regularExpression) == nil ? nil : $0 }
        return AppPreferences(language: language, menuBarIcon: file.menuBarIcon.flatMap(MenuBarIcon.init(rawValue:)) ?? .status,
                              claudeQuestions: file.claudeQuestions ?? false)
    }

    public func save(to root: URL) throws {
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        let file = File(format: Self.format, language: language, menuBarIcon: menuBarIcon.rawValue,
                        claudeQuestions: claudeQuestions)
        try encoder.encode(file).write(to: root.appending(path: Self.fileName, directoryHint: .notDirectory), options: .atomic)
    }

    /// Unknown values are read as the defaults, not refused.
    private struct File: Codable {
        var format: Int
        var language: String?
        var menuBarIcon: String?
        var claudeQuestions: Bool?
    }
}
