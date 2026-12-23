import DeckPultLink
import DeckPultProtocol
import Foundation
import Observation
import os

/// What the Settings window sets on a deck's screen. The firmware applies these two (`SettingsUpdate`); the deck does not
/// report them back, so this Mac keeps what it last set and sends it again whenever the deck connects.
public struct DeckDisplaySettings: Sendable, Equatable, Codable {
    /// 5…100: a deck at 0 would look switched off.
    public var brightness: Int
    /// 0 means never.
    public var sleepAfterSeconds: Int

    public static let firmwareDefault = DeckDisplaySettings(brightness: 100, sleepAfterSeconds: 0)
    public static let sleepChoices = [0, 60, 300, 600, 1800, 3600]

    public init(brightness: Int, sleepAfterSeconds: Int) {
        self.brightness = min(100, max(5, brightness))
        self.sleepAfterSeconds = min(24 * 3600, max(0, sleepAfterSeconds))
    }

    var update: DPSettingsUpdate {
        .with {
            $0.brightness = UInt32(brightness)
            $0.sleepAfterS = UInt32(sleepAfterSeconds)
        }
    }
}

/// Keeps each deck's screen settings in `<root>/deck-settings.json` and sends them: on a change, and after the deck
/// reported its layout (it has just linked or restarted).
@MainActor
@Observable
public final class DeckDisplaySettingsService {
    private static let log = Logger(subsystem: "org.deckpult.app", category: "deck-settings")
    private static let format = 1

    @ObservationIgnored private let file: URL
    @ObservationIgnored private let registry: DeviceRegistry
    @ObservationIgnored private let language: String?
    @ObservationIgnored private var task: Task<Void, Never>?
    public private(set) var stored: [String: DeckDisplaySettings] = [:]

    /// `language` ("en", "de", "uk"): what the deck's own screens speak, such as the pairing code and an update.
    public init(root: URL, registry: DeviceRegistry, language: String? = nil) {
        self.language = language
        file = root.appending(path: "deck-settings.json", directoryHint: .notDirectory)
        self.registry = registry
        stored = Self.load(from: file)
    }

    public func start() {
        guard task == nil else { return }
        let stream = registry.events()
        task = Task { [weak self] in
            for await event in stream {
                guard let self else { return }
                if case .message(let message) = event, case .layoutState = message.envelope.body {
                    self.send(to: message.deviceId)
                }
            }
        }
    }

    public func stop() {
        task?.cancel()
        task = nil
    }

    /// What this Mac last set, or what the firmware starts with.
    public func settings(for deviceId: String) -> DeckDisplaySettings {
        stored[deviceId] ?? .firmwareDefault
    }

    public func set(_ settings: DeckDisplaySettings, for deviceId: String) {
        guard stored[deviceId] != settings else { return }
        stored[deviceId] = settings
        save()
        send(to: deviceId)
    }

    /// Turns the deck's screen off now (as its own "screen off" key does) or wakes it. Nothing is kept: a touch on the
    /// deck wakes it as well. A deck with older firmware answers that it does not know the message.
    public func setScreen(on: Bool, for deviceId: String) {
        guard registry.devices.contains(where: { $0.id == deviceId && !$0.firmwareMismatch }) else { return }
        do {
            try registry.send(.screenPower(.with { $0.on = on }), to: deviceId)
        } catch {
            Self.log.debug("cannot turn the screen of \(deviceId, privacy: .public) \(on ? "on" : "off", privacy: .public): \(String(describing: error), privacy: .public)")
        }
    }

    /// A deck this Mac never set anything on keeps its own values and only learns the app's language.
    private func send(to deviceId: String) {
        var update = stored[deviceId]?.update ?? DPSettingsUpdate()
        if let language { update.language = language }
        guard stored[deviceId] != nil || language != nil,
              registry.devices.contains(where: { $0.id == deviceId && !$0.firmwareMismatch })
        else { return }
        do {
            try registry.send(.settingsUpdate(update), to: deviceId)
        } catch {
            Self.log.debug("cannot send settings to \(deviceId, privacy: .public): \(String(describing: error), privacy: .public)")
        }
    }

    private struct FileContent: Codable {
        var format: Int
        var decks: [String: DeckDisplaySettings]
    }

    private static func load(from file: URL) -> [String: DeckDisplaySettings] {
        guard let data = try? Data(contentsOf: file) else { return [:] }
        guard let content = try? JSONDecoder().decode(FileContent.self, from: data), content.format == format else {
            log.error("deck-settings.json cannot be read; the decks keep their own settings")
            return [:]
        }
        return content.decks
            .filter { SessionMachine.isValidDeviceId($0.key) }
            .mapValues { DeckDisplaySettings(brightness: $0.brightness, sleepAfterSeconds: $0.sleepAfterSeconds) }
    }

    private func save() {
        do {
            try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
            let encoder = JSONEncoder()
            encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
            try encoder.encode(FileContent(format: Self.format, decks: stored)).write(to: file, options: .atomic)
        } catch {
            Self.log.error("cannot save deck-settings.json: \(String(describing: error), privacy: .public)")
        }
    }
}
