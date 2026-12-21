import Foundation

/// UI strings from the shared catalogs in `i18n/` (one JSON object per language, English is the source).
///
/// Lookup order: the chosen language, then English, then the key itself (so a missing string is visible, not blank).
/// `{name}` placeholders are replaced from the arguments; unknown placeholders are left as they are.
public struct Strings: Sendable {
    public static let sourceLanguage = "en"

    /// The language actually used, e.g. "de".
    public let language: String
    private let table: [String: String]
    private let fallback: [String: String]

    /// - Parameters:
    ///   - catalogs: language code ("en", "de", …) → key → text. Must contain English.
    ///   - preferredLanguages: BCP 47 tags in the user's order, e.g. `Locale.preferredLanguages`.
    public init(catalogs: [String: [String: String]], preferredLanguages: [String]) {
        let language = Self.pickLanguage(available: Set(catalogs.keys), preferred: preferredLanguages)
        self.language = language
        self.table = catalogs[language] ?? [:]
        self.fallback = catalogs[Self.sourceLanguage] ?? [:]
    }

    public subscript(_ key: String, _ args: [String: String] = [:]) -> String {
        Self.substitute(table[key] ?? fallback[key] ?? key, args)
    }

    /// Single pass, so a value that itself contains `{x}` is never expanded again.
    static func substitute(_ text: String, _ args: [String: String]) -> String {
        var result = ""
        var rest = text[...]
        while let open = rest.firstIndex(of: "{"), let close = rest[open...].firstIndex(of: "}") {
            let name = String(rest[rest.index(after: open)..<close])
            result += rest[..<open]
            result += args[name] ?? String(rest[open...close])
            rest = rest[rest.index(after: close)...]
        }
        return result + rest
    }

    /// First preferred language whose base code ("uk" for "uk-UA") has a catalog; English otherwise.
    static func pickLanguage(available: Set<String>, preferred: [String]) -> String {
        for tag in preferred {
            let code = tag.split(whereSeparator: { $0 == "-" || $0 == "_" }).first.map { $0.lowercased() } ?? ""
            if available.contains(code) { return code }
        }
        return sourceLanguage
    }
}

extension Strings {
    /// Reads every `<language>.json` catalog from a bundle's resources.
    public static func loadCatalogs(from bundle: Bundle) throws -> [String: [String: String]] {
        let urls = bundle.urls(forResourcesWithExtension: "json", subdirectory: nil) ?? []
        var catalogs: [String: [String: String]] = [:]
        for url in urls {
            let language = url.deletingPathExtension().lastPathComponent
            catalogs[language] = try JSONDecoder().decode([String: String].self, from: Data(contentsOf: url))
        }
        guard catalogs[sourceLanguage] != nil else { throw CatalogError.missingSource(bundle.bundlePath) }
        return catalogs
    }

    /// The catalogs bundled with this module (copied from `i18n/` by the BundleI18n plugin).
    public static func bundledCatalogs() throws -> [String: [String: String]] {
        try loadCatalogs(from: .module)
    }

    /// The bundled catalogs in the language chosen in DeckPult, else the user's system language.
    public static func system(preferences: AppPreferences = AppPreferences()) throws -> Strings {
        Strings(catalogs: try bundledCatalogs(), preferredLanguages: preferences.preferredLanguages(system: Locale.preferredLanguages))
    }

    /// The languages DeckPult has texts in.
    public static func bundledLanguages() -> [String] {
        ((try? bundledCatalogs()) ?? [:]).keys.sorted()
    }
}

public enum CatalogError: Error, CustomStringConvertible {
    case missingSource(String)
    public var description: String {
        switch self {
        case .missingSource(let path): "en.json string catalog not found in \(path)"
        }
    }
}
