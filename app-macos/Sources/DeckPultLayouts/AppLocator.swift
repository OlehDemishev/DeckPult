import Foundation

/// Finds the application a host action names, and says whether it is an installed one.
///
/// Opening an application runs its code. An application in one of the usual folders was put there by the user (or the
/// system). One anywhere else, such as a download or a folder in /tmp, needs the user's approval on this computer first,
/// like a shell command (D-034): layouts and presets from other people can name any path.
public struct AppLocator: Sendable {
    public enum Location: Sendable, Equatable {
        case installed(URL)
        case elsewhere(URL)
        case missing
    }

    /// Folders whose applications open without approval. The system's own come from read-only volumes.
    public static var installedFolders: [String] {
        ["/Applications", "/System/Applications", "/System/Library/CoreServices", "/System/Cryptexes/App",
         "/System/Volumes/Preboot/Cryptexes/App",
         FileManager.default.homeDirectoryForCurrentUser.appending(path: "Applications").path]
    }

    /// Folders in which an application is looked up by name.
    static var namedFolders: [String] {
        ["/Applications", "/System/Applications", "/System/Applications/Utilities",
         FileManager.default.homeDirectoryForCurrentUser.appending(path: "Applications").path]
    }

    private let installed: [String]
    private let named: [String]
    private let byBundleId: @Sendable (String) -> URL?

    public init(installedFolders: [String]? = nil, byBundleId: @escaping @Sendable (String) -> URL?) {
        installed = installedFolders ?? Self.installedFolders
        named = installedFolders ?? Self.namedFolders
        self.byBundleId = byBundleId
    }

    /// `query` is a path (from `/` or `~`), a bundle id or an application's name.
    public func locate(_ query: String) -> Location {
        let query = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !query.isEmpty, !query.contains("\0") else { return .missing }
        if query.hasPrefix("/") || query.hasPrefix("~") {
            return judge(URL(filePath: (query as NSString).expandingTildeInPath))
        }
        // "../../tmp/Evil" is no name.
        guard !query.contains("/") else { return .missing }
        if let url = byBundleId(query) { return judge(url) }
        let wanted = query.lowercased().hasSuffix(".app") ? query.lowercased() : "\(query.lowercased()).app"
        for folder in named {
            let items = (try? FileManager.default.contentsOfDirectory(atPath: folder)) ?? []
            if let match = items.first(where: { $0.lowercased() == wanted }) {
                return judge(URL(filePath: folder).appending(path: match))
            }
        }
        return .missing
    }

    private func judge(_ url: URL) -> Location {
        // Without "." and "..", so that "/Applications/../tmp/X.app" counts as what it is.
        let url = url.standardized
        var isFolder: ObjCBool = false
        guard url.pathExtension.lowercased() == "app",
              FileManager.default.fileExists(atPath: url.path, isDirectory: &isFolder), isFolder.boolValue
        else { return .missing }
        return installed.contains { url.path.hasPrefix($0 + "/") } ? .installed(url) : .elsewhere(url)
    }
}
