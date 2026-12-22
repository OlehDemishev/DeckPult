import AppKit
import DeckPultCore
import Observation
import os

/// The app's own settings (`AppPreferences`) as the windows see them; saved on every change.
@MainActor
@Observable
final class Preferences {
    private(set) var value: AppPreferences
    /// The language the texts were loaded in at launch; another one takes a restart.
    let launchLanguage: String
    /// Whether this run shows Claude's questions; a change takes a restart.
    let launchClaudeQuestions: Bool
    @ObservationIgnored private let root: URL

    init(root: URL, value: AppPreferences, launchLanguage: String) {
        self.root = root
        self.value = value
        launchClaudeQuestions = value.claudeQuestions
        self.launchLanguage = launchLanguage
    }

    func change(_ edit: (inout AppPreferences) -> Void) {
        var next = value
        edit(&next)
        guard next != value else { return }
        value = next
        do {
            try next.save(to: root)
        } catch {
            Logger(subsystem: "org.deckpult.app", category: "app").error("cannot save app settings: \(error, privacy: .public)")
        }
    }

    /// The language a restart would bring.
    var languageAfterRestart: String {
        (try? Strings.system(preferences: value).language) ?? launchLanguage
    }

    /// Quits and starts this app again once this process is gone (one copy at a time: `InstanceLock`).
    static func relaunch() {
        let bundle = Bundle.main.bundleURL
        let target = bundle.pathExtension == "app" ? bundle.path : (Bundle.main.executablePath ?? "")
        let command = bundle.pathExtension == "app"
            ? #"while kill -0 "$1" 2>/dev/null; do sleep 0.2; done; exec /usr/bin/open "$2""#
            : #"while kill -0 "$1" 2>/dev/null; do sleep 0.2; done; exec "$2""#
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/bin/sh")
        process.arguments = ["-c", command, "sh", String(ProcessInfo.processInfo.processIdentifier), target]
        do {
            try process.run()
            NSApplication.shared.terminate(nil)
        } catch {
            Logger(subsystem: "org.deckpult.app", category: "app").error("cannot restart: \(error, privacy: .public)")
        }
    }
}

/// Opening DeckPult while it runs opens its Settings: with the menu bar icon hidden, that is the way in. The second
/// copy only posts this and quits; the data folder tells a developer copy from the installed app.
enum OpenSettingsRequest {
    static let name = Notification.Name("org.deckpult.app.open-settings")

    static func post(dataFolder: URL) {
        DistributedNotificationCenter.default().postNotificationName(
            name, object: dataFolder.standardizedFileURL.path, userInfo: nil, deliverImmediately: true)
    }

    static func observe(dataFolder: URL, _ handler: @escaping @MainActor () -> Void) -> NSObjectProtocol {
        DistributedNotificationCenter.default().addObserver(
            forName: name, object: dataFolder.standardizedFileURL.path, queue: .main) { _ in
            MainActor.assumeIsolated { handler() }
        }
    }
}
