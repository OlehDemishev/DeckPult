import AppKit
import DeckPultLayouts
import Foundation
import os

/// Executes host-side actions on macOS using AppKit (`NSWorkspace`) and `Process`.
struct MacOSActionExecutor: HostActionExecutor {
    private static let log = Logger(subsystem: "org.deckpult.app", category: "actions")

    func openApp(_ app: String) async throws {
        let query = app.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !query.isEmpty else {
            throw HostActionError.executionFailed("empty application name")
        }
        try await MainActor.run {
            let workspace = NSWorkspace.shared
            // 1. If already running (matching bundle ID or localized name), activate it immediately.
            let lower = query.lowercased()
            if let running = workspace.runningApplications.first(where: {
                $0.bundleIdentifier?.lowercased() == lower || $0.localizedName?.lowercased() == lower
            }) {
                running.activate(options: [.activateAllWindows])
                if let url = running.bundleURL {
                    let cfg = NSWorkspace.OpenConfiguration()
                    cfg.activates = true
                    workspace.openApplication(at: url, configuration: cfg, completionHandler: nil)
                }
                return
            }

            // 2. Resolve application URL by path, bundle ID, or standard Applications folders.
            guard let url = Self.resolveAppURL(query) else {
                throw HostActionError.executionFailed("application not found: \(query)")
            }
            let cfg = NSWorkspace.OpenConfiguration()
            cfg.activates = true
            workspace.openApplication(at: url, configuration: cfg) { _, error in
                if let error {
                    Self.log.error("openApplication failed: \(error.localizedDescription, privacy: .public)")
                }
            }
        }
    }

    func openURL(_ url: URL) async throws {
        let opened = await MainActor.run {
            NSWorkspace.shared.open(url)
        }
        if !opened {
            throw HostActionError.executionFailed("cannot open URL")
        }
    }

    func runShell(_ command: String, workingDir: String?) async throws {
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, any Error>) in
            let process = Process()
            process.executableURL = URL(filePath: "/bin/zsh")
            process.arguments = ["-lc", command]
            if let workingDir, !workingDir.isEmpty {
                let expanded = (workingDir as NSString).expandingTildeInPath
                process.currentDirectoryURL = URL(filePath: expanded, directoryHint: .isDirectory)
            }
            process.standardInput = FileHandle.nullDevice
            process.standardOutput = FileHandle.nullDevice
            process.standardError = FileHandle.nullDevice
            process.terminationHandler = { proc in
                if proc.terminationStatus == 0 {
                    continuation.resume()
                } else {
                    continuation.resume(throwing: HostActionError.executionFailed("exit code \(proc.terminationStatus)"))
                }
            }
            do {
                try process.run()
            } catch {
                continuation.resume(throwing: HostActionError.executionFailed(error.localizedDescription))
            }
        }
    }

    private static func resolveAppURL(_ query: String) -> URL? {
        let fm = FileManager.default
        if query.hasPrefix("/") || query.hasPrefix("~") {
            let expanded = (query as NSString).expandingTildeInPath
            if fm.fileExists(atPath: expanded) {
                return URL(filePath: expanded)
            }
        }
        if let byBundle = NSWorkspace.shared.urlForApplication(withBundleIdentifier: query) {
            return byBundle
        }
        let targetName = query.lowercased().hasSuffix(".app") ? query.lowercased() : "\(query.lowercased()).app"
        let dirs = [
            URL(filePath: "/Applications", directoryHint: .isDirectory),
            URL(filePath: "/System/Applications", directoryHint: .isDirectory),
            URL(filePath: "/System/Applications/Utilities", directoryHint: .isDirectory),
            fm.homeDirectoryForCurrentUser.appending(path: "Applications", directoryHint: .isDirectory),
        ]
        for dir in dirs {
            let direct = dir.appending(path: query.hasSuffix(".app") ? query : "\(query).app")
            if fm.fileExists(atPath: direct.path) { return direct }
            if let items = try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil) {
                if let match = items.first(where: { $0.lastPathComponent.lowercased() == targetName }) {
                    return match
                }
            }
        }
        return nil
    }
}

/// Watches the frontmost macOS application via `NSWorkspace` notifications and notifies `ActionEngine` for
/// per-app automatic page switching (D-050).
@MainActor
final class ActiveAppWatcher {
    private let onActivate: @MainActor (String?, String?) -> Void
    private var token: (any NSObjectProtocol)?

    init(onActivate: @escaping @MainActor (String?, String?) -> Void) {
        self.onActivate = onActivate
    }

    func start() {
        guard token == nil else { return }
        token = NSWorkspace.shared.notificationCenter.addObserver(
            forName: NSWorkspace.didActivateApplicationNotification,
            object: nil,
            queue: .main
        ) { [weak self] notification in
            let app = notification.userInfo?[NSWorkspace.applicationUserInfoKey] as? NSRunningApplication
            let bundleId = app?.bundleIdentifier
            let name = app?.localizedName
            MainActor.assumeIsolated {
                self?.onActivate(bundleId, name)
            }
        }
    }

    func stop() {
        if let token {
            NSWorkspace.shared.notificationCenter.removeObserver(token)
            self.token = nil
        }
    }
}

/// Enumerates installed and running macOS applications for the editor's app picker.
@MainActor
enum InstalledApps {
    static func list() -> [InstalledAppInfo] {
        let fm = FileManager.default
        var byKey: [String: InstalledAppInfo] = [:]

        let dirs = [
            URL(filePath: "/Applications", directoryHint: .isDirectory),
            URL(filePath: "/System/Applications", directoryHint: .isDirectory),
            URL(filePath: "/System/Applications/Utilities", directoryHint: .isDirectory),
            fm.homeDirectoryForCurrentUser.appending(path: "Applications", directoryHint: .isDirectory),
        ]

        for dir in dirs {
            guard let items = try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil) else { continue }
            for url in items where url.pathExtension.lowercased() == "app" {
                let bundle = Bundle(url: url)
                let bundleId = bundle?.bundleIdentifier ?? ""
                let name = (bundle?.object(forInfoDictionaryKey: "CFBundleDisplayName") as? String)
                    ?? (bundle?.object(forInfoDictionaryKey: "CFBundleName") as? String)
                    ?? url.deletingPathExtension().lastPathComponent
                let key = bundleId.isEmpty ? name.lowercased() : bundleId.lowercased()
                if byKey[key] == nil {
                    byKey[key] = InstalledAppInfo(name: name, bundleId: bundleId, path: url.path)
                }
            }
        }

        for app in NSWorkspace.shared.runningApplications where app.activationPolicy == .regular {
            guard let name = app.localizedName, !name.isEmpty else { continue }
            let bundleId = app.bundleIdentifier ?? ""
            let path = app.bundleURL?.path ?? ""
            let key = bundleId.isEmpty ? name.lowercased() : bundleId.lowercased()
            if byKey[key] == nil {
                byKey[key] = InstalledAppInfo(name: name, bundleId: bundleId, path: path)
            }
        }

        return byKey.values.sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
    }
}
