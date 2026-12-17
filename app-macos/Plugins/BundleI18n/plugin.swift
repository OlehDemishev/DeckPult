import Foundation
import PackagePlugin

/// Copies the shared string catalogs (`<repo>/i18n/*.json`) into the target's resource bundle,
/// so `i18n/` stays the only source of truth and no copies are committed under `app-macos/`.
@main
struct BundleI18n: BuildToolPlugin {
    func createBuildCommands(context: PluginContext, target: Target) throws -> [Command] {
        let i18n = context.package.directoryURL.deletingLastPathComponent().appending(path: "i18n")
        let catalogs = try FileManager.default.contentsOfDirectory(at: i18n, includingPropertiesForKeys: nil)
            .filter { $0.pathExtension == "json" }
            .sorted { $0.lastPathComponent < $1.lastPathComponent }
        guard !catalogs.isEmpty else { throw PluginError.noCatalogs(i18n.path) }

        return catalogs.map { catalog in
            let output = context.pluginWorkDirectoryURL.appending(path: catalog.lastPathComponent)
            return .buildCommand(
                displayName: "Bundling i18n/\(catalog.lastPathComponent)",
                executable: URL(filePath: "/bin/cp"),
                arguments: [catalog.path, output.path],
                inputFiles: [catalog],
                outputFiles: [output]
            )
        }
    }
}

enum PluginError: Error, CustomStringConvertible {
    case noCatalogs(String)
    var description: String {
        switch self {
        case .noCatalogs(let dir): "no *.json string catalogs found in \(dir)"
        }
    }
}
