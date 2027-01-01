import DeckPultLink
import DeckPultProtocol
import Foundation
import Observation
import os

/// Dark or light colours on a deck; `system` follows this Mac, `schedule` the clock.
public enum DeckAppearance: String, Sendable, Codable, CaseIterable {
    case dark, light, system, schedule

    /// The colours change without the user.
    public var isAutomatic: Bool { self == .system || self == .schedule }
}

/// When a deck on a schedule is light, in minutes after midnight. `darkFrom` may be the earlier one: light over night.
public struct LightHours: Sendable, Equatable, Codable {
    public var lightFrom: Int
    public var darkFrom: Int

    public static let standard = LightHours(lightFrom: 7 * 60, darkFrom: 20 * 60)

    public init(lightFrom: Int, darkFrom: Int) {
        self.lightFrom = min(24 * 60 - 1, max(0, lightFrom))
        self.darkFrom = min(24 * 60 - 1, max(0, darkFrom))
    }

    /// Two equal times leave no dark hours.
    func isLight(at minute: Int) -> Bool {
        lightFrom < darkFrom ? (lightFrom..<darkFrom).contains(minute) : minute >= lightFrom || minute < darkFrom
    }
}

/// Less light over night: from `from` to `to` (minutes after midnight, usually over midnight) the deck gets `brightness`
/// in place of its own, if that is lower.
public struct NightDim: Sendable, Equatable, Codable {
    public var brightness: Int
    public var from: Int
    public var to: Int

    public static let standard = NightDim(brightness: 20, from: 22 * 60, to: 7 * 60)

    public init(brightness: Int, from: Int, to: Int) {
        self.brightness = min(100, max(5, brightness))
        self.from = min(24 * 60 - 1, max(0, from))
        self.to = min(24 * 60 - 1, max(0, to))
    }

    /// Two equal times mean all day.
    func isNight(at minute: Int) -> Bool {
        LightHours(lightFrom: from, darkFrom: to).isLight(at: minute)
    }
}

/// What the Settings window sets on a deck's screen. The firmware applies these (`SettingsUpdate`); the deck does not
/// report them back, so this Mac keeps what it last set and sends it again whenever the deck connects.
public struct DeckDisplaySettings: Sendable, Equatable, Codable {
    /// 5…100: a deck at 0 would look switched off.
    public var brightness: Int
    /// 0 means never.
    public var sleepAfterSeconds: Int
    public var appearance: DeckAppearance
    public var lightHours: LightHours
    /// Set while the user's own choice on the deck stands against the automatic one: the automatic value they switched
    /// away from. It ends when the automatic value changes, as with the switch in macOS's Control Center.
    public var switchedFrom: Bool?
    /// nil = the same brightness day and night.
    public var nightDim: NightDim?
    /// A sleeping deck shows the time, dimmed, in place of a dark screen.
    public var clockWhenIdle: Bool

    public static let firmwareDefault = DeckDisplaySettings(brightness: 100, sleepAfterSeconds: 0)
    public static let sleepChoices = [0, 60, 300, 600, 1800, 3600]

    public init(brightness: Int, sleepAfterSeconds: Int, appearance: DeckAppearance = .dark,
                lightHours: LightHours = .standard, switchedFrom: Bool? = nil, nightDim: NightDim? = nil,
                clockWhenIdle: Bool = false) {
        self.appearance = appearance
        self.lightHours = lightHours
        self.switchedFrom = switchedFrom
        self.nightDim = nightDim
        self.clockWhenIdle = clockWhenIdle
        self.brightness = min(100, max(5, brightness))
        self.sleepAfterSeconds = min(24 * 3600, max(0, sleepAfterSeconds))
    }

    /// A file from before the appearance could be chosen has none: dark, as the decks were. So is one this version does
    /// not know.
    public init(from decoder: any Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        let appearance = try values.decodeIfPresent(String.self, forKey: .appearance)
        self.init(brightness: try values.decode(Int.self, forKey: .brightness),
                  sleepAfterSeconds: try values.decode(Int.self, forKey: .sleepAfterSeconds),
                  appearance: appearance.flatMap(DeckAppearance.init) ?? .dark,
                  lightHours: (try values.decodeIfPresent(LightHours.self, forKey: .lightHours)).map {
                      LightHours(lightFrom: $0.lightFrom, darkFrom: $0.darkFrom)
                  } ?? .standard,
                  switchedFrom: try values.decodeIfPresent(Bool.self, forKey: .switchedFrom),
                  nightDim: (try values.decodeIfPresent(NightDim.self, forKey: .nightDim)).map {
                      NightDim(brightness: $0.brightness, from: $0.from, to: $0.to)
                  },
                  clockWhenIdle: try values.decodeIfPresent(Bool.self, forKey: .clockWhenIdle) ?? false)
    }

    /// What the screen is set to at this minute of the day.
    func brightness(at minute: Int) -> Int {
        guard let nightDim, nightDim.isNight(at: minute) else { return brightness }
        return min(brightness, nightDim.brightness)
    }

    func update(light: Bool, minute: Int) -> DPSettingsUpdate {
        .with {
            $0.brightness = UInt32(brightness(at: minute))
            $0.sleepAfterS = UInt32(sleepAfterSeconds)
            $0.screensaver = clockWhenIdle ? "clock" : "off"
            $0.light = light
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
    @ObservationIgnored private let minuteOfDay: @MainActor () -> Int
    @ObservationIgnored private let secondOfDay: @MainActor () -> Int
    /// What time each deck was last told, and when: a deck counts on by itself.
    @ObservationIgnored private var told: [String: (second: Int, at: ContinuousClock.Instant)] = [:]
    @ObservationIgnored private var task: Task<Void, Never>?
    @ObservationIgnored private var clock: Task<Void, Never>?
    /// What each deck on a schedule was last told, before the user's own switch.
    @ObservationIgnored private var scheduled: [String: Bool] = [:]
    /// The brightness each deck with night hours was last given.
    @ObservationIgnored private var dimmed: [String: Int] = [:]
    public private(set) var stored: [String: DeckDisplaySettings] = [:]
    /// Whether this Mac shows light colours. The app keeps it current; decks set to `system` follow at once.
    @ObservationIgnored public var macIsLight = false {
        didSet {
            guard macIsLight != oldValue else { return }
            automaticChanged(for: stored.filter { $0.value.appearance == .system }.map(\.key), to: macIsLight)
        }
    }

    /// Runs when `isLight` may answer differently for a deck.
    @ObservationIgnored public var onAppearanceChange: (() -> Void)?

    /// `language` ("en", "de", "uk"): what the deck's own screens speak, such as the pairing code and an update.
    /// `minuteOfDay`: the clock for decks on a schedule, `secondOfDay`: the time the decks are told; fakes in tests.
    public init(root: URL, registry: DeviceRegistry, language: String? = nil,
                minuteOfDay: @escaping @MainActor () -> Int = DeckDisplaySettingsService.currentMinute,
                secondOfDay: @escaping @MainActor () -> Int = DeckDisplaySettingsService.currentSecond) {
        self.language = language
        self.minuteOfDay = minuteOfDay
        self.secondOfDay = secondOfDay
        file = root.appending(path: "deck-settings.json", directoryHint: .notDirectory)
        self.registry = registry
        stored = Self.load(from: file)
        for (deviceId, settings) in stored where settings.appearance == .schedule {
            // Without a switch by the user there is nothing to compare; with one, it holds until the next change.
            scheduled[deviceId] = settings.switchedFrom ?? settings.lightHours.isLight(at: minuteOfDay())
        }
        for (deviceId, settings) in stored where settings.nightDim != nil {
            dimmed[deviceId] = settings.brightness(at: minuteOfDay())
        }
    }

    public static func currentMinute() -> Int {
        let now = Calendar.current.dateComponents([.hour, .minute], from: Date())
        return (now.hour ?? 0) * 60 + (now.minute ?? 0)
    }

    public static func currentSecond() -> Int {
        let now = Calendar.current.dateComponents([.hour, .minute, .second], from: Date())
        return (now.hour ?? 0) * 3600 + (now.minute ?? 0) * 60 + (now.second ?? 0)
    }

    /// Tells a deck the time again after an hour, or as soon as its own count is off: another time zone, summer time,
    /// a clock set by hand.
    public func checkClocks(at instant: ContinuousClock.Instant = .now) {
        let second = secondOfDay()
        for (deviceId, last) in told {
            let passed = Int(last.at.duration(to: instant).components.seconds)
            let apart = abs((last.second + passed - second) % 86400)
            if passed >= 3600 || min(apart, 86400 - apart) > 5 {
                send(DPSettingsUpdate(), to: deviceId)
            }
        }
    }

    public func start() {
        guard task == nil else { return }
        // The Mac changed while the app was not running: a switch made before that is over.
        for (deviceId, settings) in stored where settings.appearance == .system && settings.switchedFrom == !macIsLight {
            stored[deviceId]?.switchedFrom = nil
        }
        let stream = registry.events()
        task = Task { [weak self] in
            for await event in stream {
                guard let self else { return }
                guard case .message(let message) = event else { continue }
                switch message.envelope.body {
                case .layoutState: self.send(to: message.deviceId)
                case .keyEvent(let key) where key.pageID == SideStrips.pageId && key.press == .down:
                    // The deck has already changed its colours (D-059).
                    if key.keyID == "light" || key.keyID == "dark" {
                        self.choose(light: key.keyID == "light", for: message.deviceId)
                    }
                default: break
                }
            }
        }
        // Looks at the clock instead of sleeping until the next change: that also covers a Mac that slept, another time
        // zone and a clock set by hand.
        clock = Task { [weak self] in
            while !Task.isCancelled {
                self?.checkSchedules()
                self?.checkClocks()
                try? await Task.sleep(for: .seconds(10))
            }
        }
    }

    public func stop() {
        task?.cancel()
        task = nil
        clock?.cancel()
        clock = nil
    }

    /// Tells the decks on a schedule whose time has come.
    public func checkSchedules() {
        let minute = minuteOfDay()
        for (deviceId, settings) in stored where settings.appearance == .schedule {
            let light = settings.lightHours.isLight(at: minute)
            guard scheduled[deviceId] != light else { continue }
            scheduled[deviceId] = light
            automaticChanged(for: [deviceId], to: light)
        }
        for (deviceId, settings) in stored where settings.nightDim != nil {
            let brightness = settings.brightness(at: minute)
            guard dimmed[deviceId] != brightness else { continue }
            dimmed[deviceId] = brightness
            send(to: deviceId)
        }
    }

    /// The user's own switch ends here.
    private func automaticChanged(for decks: [String], to light: Bool) {
        let ended = decks.filter { stored[$0]?.switchedFrom.map { $0 != light } ?? false }
        for deviceId in ended { stored[deviceId]?.switchedFrom = nil }
        if !ended.isEmpty { save() }
        for deviceId in decks { send(to: deviceId) }
        onAppearanceChange?()
    }

    /// The key on the deck: with fixed colours it changes the setting, else it holds until the next automatic change.
    private func choose(light: Bool, for deviceId: String) {
        var settings = settings(for: deviceId)
        if settings.appearance.isAutomatic {
            let automatic = automaticIsLight(settings)
            settings.switchedFrom = light == automatic ? nil : automatic
        } else {
            settings.appearance = light ? .light : .dark
        }
        set(settings, for: deviceId)
    }

    private func automaticIsLight(_ settings: DeckDisplaySettings) -> Bool {
        settings.appearance == .system ? macIsLight : settings.lightHours.isLight(at: minuteOfDay())
    }

    /// What this Mac last set, or what the firmware starts with.
    public func settings(for deviceId: String) -> DeckDisplaySettings {
        stored[deviceId] ?? .firmwareDefault
    }

    /// Whether this Mac has the deck show light colours.
    public func isLight(_ deviceId: String) -> Bool {
        let settings = settings(for: deviceId)
        guard settings.appearance.isAutomatic else { return settings.appearance == .light }
        let automatic = automaticIsLight(settings)
        return settings.switchedFrom == automatic ? !automatic : automatic
    }

    public func set(_ settings: DeckDisplaySettings, for deviceId: String) {
        guard stored[deviceId] != settings else { return }
        let wasLight = isLight(deviceId)
        stored[deviceId] = settings
        scheduled[deviceId] = settings.appearance == .schedule ? automaticIsLight(settings) : nil
        dimmed[deviceId] = settings.nightDim == nil ? nil : settings.brightness(at: minuteOfDay())
        save()
        send(to: deviceId)
        if isLight(deviceId) != wasLight { onAppearanceChange?() }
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
        var update = stored[deviceId]?.update(light: isLight(deviceId), minute: minuteOfDay()) ?? DPSettingsUpdate()
        if let language { update.language = language }
        guard stored[deviceId] != nil || language != nil else { return }
        send(update, to: deviceId)
    }

    /// Every update carries the time.
    private func send(_ settings: DPSettingsUpdate, to deviceId: String) {
        guard registry.devices.contains(where: { $0.id == deviceId && !$0.firmwareMismatch }) else {
            told[deviceId] = nil
            return
        }
        var update = settings
        let second = secondOfDay()
        update.clockS = UInt32(second)
        do {
            try registry.send(.settingsUpdate(update), to: deviceId)
            told[deviceId] = (second, .now)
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
