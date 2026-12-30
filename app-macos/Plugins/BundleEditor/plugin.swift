import Foundation
import PackagePlugin

/// Copies the built editor (`<repo>/editor/dist`, made by `npm run build` in `editor/`) into the target's resource
/// bundle as the folder `Editor`, keeping its structure. Without a build the folder is empty: the app still builds and
/// its editor window says that the editor is missing. The web deck (`<repo>/deck-web/dist`) becomes `WebDeck` in the same
/// way; without it the app does not offer one. Like BundleI18n, nothing is committed under `app-macos/`.
@main
struct BundleEditor: BuildToolPlugin {
    func createBuildCommands(context: PluginContext, target: Target) throws -> [Command] {
        [copy("editor", as: "Editor", context: context), copy("deck-web", as: "WebDeck", context: context)]
    }

    private func copy(_ part: String, as name: String, context: PluginContext) -> Command {
        let dist = context.package.directoryURL.deletingLastPathComponent().appending(path: "\(part)/dist")
        let output = context.pluginWorkDirectoryURL.appending(path: name)
        // Every file is an input, so a new editor build is copied again; the plugin runs on every build, so a build
        // that appears or disappears is noticed too.
        let files = (FileManager.default.subpaths(atPath: dist.path) ?? [])
            .map { dist.appending(path: $0) }
            .filter { (try? $0.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true }
            .sorted { $0.path < $1.path }
        return .buildCommand(
            displayName: files.isEmpty ? "No build in \(part)/dist" : "Bundling \(part)/dist (\(files.count) files)",
            executable: URL(filePath: "/bin/sh"),
            arguments: [
                "-c", #"rm -rf "$2" && mkdir -p "$2" && if [ -f "$1/index.html" ]; then cp -R "$1/" "$2/"; fi"#,
                "bundle-editor", dist.path, output.path,
            ],
            inputFiles: files,
            outputFiles: [output]
        )
    }
}
