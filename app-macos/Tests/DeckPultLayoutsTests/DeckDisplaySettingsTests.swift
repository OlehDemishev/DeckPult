@testable import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import Foundation
import Testing

@Suite("Deck screen settings")
struct DeckDisplaySettingsTests {
    @Test @MainActor func aChangeIsSentKeptAndSentAgainWhenTheDeckComesBack() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let service = DeckDisplaySettingsService(root: root, registry: registry)
        service.start()
        defer { service.stop() }
        let deck = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        func updates() -> [DPSettingsUpdate] {
            deck.received.compactMap { if case .settingsUpdate(let u) = $0.body { u } else { nil } }
        }

        // Never set on this Mac: the deck keeps its own values, nothing is sent.
        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 })
        try await Task.sleep(for: .milliseconds(200))
        #expect(updates().isEmpty)
        #expect(service.settings(for: deck.deviceId) == .firmwareDefault)

        service.set(DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 600), for: deck.deviceId)
        #expect(await eventually { updates().last?.brightness == 40 && updates().last?.sleepAfterS == 600 })
        // The same values again send nothing.
        let sent = updates().count
        service.set(DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 600), for: deck.deviceId)
        #expect(updates().count == sent)

        // A new run of the app reads the file and tells the deck again when it links.
        deck.disconnectAll()
        #expect(await eventually { registry.devices.isEmpty })
        let again = DeckDisplaySettingsService(root: root, registry: registry)
        again.start()
        defer { again.stop() }
        #expect(again.settings(for: deck.deviceId) == DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 600))
        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { updates().count >= sent + 1 })
    }

    @Test @MainActor func everyDeckLearnsTheAppsLanguageAndNothingElse() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let service = DeckDisplaySettingsService(root: root, registry: registry, language: "uk")
        service.start()
        defer { service.stop() }
        let deck = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        func updates() -> [DPSettingsUpdate] {
            deck.received.compactMap { if case .settingsUpdate(let u) = $0.body { u } else { nil } }
        }
        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { updates().last?.language == "uk" })
        #expect(updates().allSatisfy { !$0.hasBrightness && !$0.hasSleepAfterS })
        service.set(DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 600), for: deck.deviceId)
        #expect(await eventually { updates().last?.brightness == 40 && updates().last?.language == "uk" })
    }

    @Test @MainActor func aDeckCanFollowTheMacsAppearance() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let service = DeckDisplaySettingsService(root: root, registry: registry)
        let deck = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        func light() -> [Bool] {
            deck.received.compactMap { if case .settingsUpdate(let u) = $0.body, u.hasLight { u.light } else { nil } }
        }
        var changes = 0
        service.onAppearanceChange = { changes += 1 }
        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 })
        service.macIsLight = true  // nothing chosen for this deck: it keeps its own colours
        service.set(DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 0), for: deck.deviceId)
        #expect(await eventually { light() == [false] })
        service.set(DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 0, appearance: .system), for: deck.deviceId)
        #expect(await eventually { light() == [false, true] })
        service.macIsLight = false
        #expect(await eventually { light() == [false, true, false] })
        service.set(DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 0, appearance: .light), for: deck.deviceId)
        #expect(await eventually { light() == [false, true, false, true] })
        service.macIsLight = true
        #expect(light().count == 4)
        #expect(service.isLight(deck.deviceId) && !service.isLight("dp-000000000000"))
        // the Mac three times, the deck to "like the Mac" and to light
        #expect(changes == 5)
        #expect(DeckDisplaySettingsService(root: root, registry: registry).settings(for: deck.deviceId).appearance == .light)
    }

    @Test @MainActor func aDeckFollowsItsScheduleAndAKeyOnTheDeckHoldsUntilTheNextChange() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        var minute = 12 * 60
        func make() -> DeckDisplaySettingsService {
            DeckDisplaySettingsService(root: root, registry: registry, minuteOfDay: { minute })
        }
        let service = make()
        service.start()
        defer { service.stop() }
        let deck = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        let id = deck.deviceId
        func light() -> [Bool] {
            deck.received.compactMap { if case .settingsUpdate(let u) = $0.body, u.hasLight { u.light } else { nil } }
        }
        func press(_ key: String) throws {
            deck.send(.keyEvent(.with { $0.pageID = "@side"; $0.keyID = key; $0.press = .down }), on: try #require(deck.bestLink))
        }
        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 && deck.bestLink != nil })
        service.set(DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 0, appearance: .schedule,
                                        lightHours: LightHours(lightFrom: 8 * 60, darkFrom: 19 * 60 + 30)), for: id)
        #expect(await eventually { light().last == true })
        // Counted here and not on the deck: it gets the same colours again when it reports its layout.
        var changes = 0
        service.onAppearanceChange = { changes += 1 }
        minute = 19 * 60 + 29
        service.checkSchedules()
        #expect(changes == 0)
        minute = 19 * 60 + 30
        service.checkSchedules()
        service.checkSchedules()
        #expect(changes == 1)
        #expect(await eventually { light().last == false })

        // The key on the deck: light in the evening, also after a restart of the app, until the morning.
        try press("light")
        #expect(await eventually { service.isLight(id) })
        #expect(service.settings(for: id).appearance == .schedule)
        #expect(make().isLight(id))
        minute = 8 * 60
        service.checkSchedules()
        #expect(service.settings(for: id).switchedFrom == nil && service.isLight(id))
        minute = 20 * 60
        service.checkSchedules()
        #expect(!service.isLight(id))

        // With fixed colours the key changes the setting itself.
        service.set(DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 0, appearance: .light), for: id)
        try press("dark")
        #expect(await eventually { service.settings(for: id).appearance == .dark })
    }

    @Test @MainActor func aSwitchOnTheDeckEndsWhenTheMacChanges() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let id = "dp-0123456789ab"
        let service = DeckDisplaySettingsService(root: root, registry: registry)
        service.set(DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 0, appearance: .system, switchedFrom: false), for: id)
        #expect(service.isLight(id))
        service.macIsLight = true
        #expect(service.isLight(id) && service.settings(for: id).switchedFrom == nil)
        service.macIsLight = false
        #expect(!service.isLight(id))

        // The Mac changed while the app was not running.
        service.set(DeckDisplaySettings(brightness: 40, sleepAfterSeconds: 0, appearance: .system, switchedFrom: true), for: id)
        let again = DeckDisplaySettingsService(root: root, registry: registry)
        again.start()
        defer { again.stop() }
        again.macIsLight = true
        #expect(again.isLight(id))
    }

    @Test @MainActor func overNightADeckGetsLessLightAndItsOwnInTheMorning() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        var minute = 12 * 60
        let service = DeckDisplaySettingsService(root: root, registry: registry, minuteOfDay: { minute })
        let deck = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        func brightness() -> [UInt32] {
            deck.received.compactMap { if case .settingsUpdate(let u) = $0.body, u.hasBrightness { u.brightness } else { nil } }
        }
        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 })
        service.set(DeckDisplaySettings(brightness: 80, sleepAfterSeconds: 0,
                                        nightDim: NightDim(brightness: 20, from: 22 * 60, to: 7 * 60)), for: deck.deviceId)
        #expect(await eventually { brightness().last == 80 })
        let sent = brightness().count
        service.checkSchedules()
        #expect(brightness().count == sent)
        minute = 22 * 60
        service.checkSchedules()
        #expect(await eventually { brightness().last == 20 })
        minute = 7 * 60
        service.checkSchedules()
        #expect(await eventually { brightness().last == 80 })

        // The hours are kept, and a run that starts at night starts dim.
        minute = 3 * 60
        let again = DeckDisplaySettingsService(root: root, registry: registry, minuteOfDay: { minute })
        #expect(again.settings(for: deck.deviceId).brightness(at: minute) == 20)
        // Night never makes a deck brighter than the day.
        #expect(DeckDisplaySettings(brightness: 10, sleepAfterSeconds: 0, nightDim: .standard).brightness(at: minute) == 10)
    }

    @Test @MainActor func aDeckIsToldTheTimeAndWhatToShowAsleep() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        var second = 14 * 3600 + 5 * 60
        let service = DeckDisplaySettingsService(root: root, registry: registry, secondOfDay: { second })
        let deck = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        func updates() -> [DPSettingsUpdate] {
            deck.received.compactMap { if case .settingsUpdate(let u) = $0.body { u } else { nil } }
        }
        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 })
        service.set(DeckDisplaySettings(brightness: 80, sleepAfterSeconds: 60, clockWhenIdle: true), for: deck.deviceId)
        #expect(await eventually { updates().last?.screensaver == "clock" && updates().last?.clockS == UInt32(second) })

        // While the deck's own count is right, nothing is sent.
        let sent = updates().count
        service.checkClocks()
        #expect(updates().count == sent)
        // Summer time: told again at once, with nothing but the time.
        second += 3600
        service.checkClocks()
        #expect(await eventually { updates().count == sent + 1 })
        #expect(updates().last?.clockS == UInt32(second))
        #expect(updates().last?.hasBrightness == false)
        // And after an hour in any case.
        second += 3600
        service.checkClocks(at: .now + .seconds(3600))
        #expect(await eventually { updates().count == sent + 2 })
    }

    @Test func theLightHoursMayGoOverMidnight() throws {
        let night = LightHours(lightFrom: 22 * 60, darkFrom: 6 * 60)
        #expect(night.isLight(at: 23 * 60) && night.isLight(at: 0) && !night.isLight(at: 6 * 60) && !night.isLight(at: 12 * 60))
        #expect(LightHours(lightFrom: -5, darkFrom: 9_999) == LightHours(lightFrom: 0, darkFrom: 24 * 60 - 1))
        let settings = DeckDisplaySettings(brightness: 70, sleepAfterSeconds: 60, appearance: .schedule, lightHours: night)
        #expect(try JSONDecoder().decode(DeckDisplaySettings.self, from: JSONEncoder().encode(settings)) == settings)
    }

    @Test func aFileWithoutAnAppearanceMeansDark() throws {
        let old = try JSONDecoder().decode(DeckDisplaySettings.self, from: Data(#"{"brightness": 70, "sleepAfterSeconds": 60}"#.utf8))
        #expect(old == DeckDisplaySettings(brightness: 70, sleepAfterSeconds: 60, appearance: .dark))
        let newer = try JSONDecoder().decode(DeckDisplaySettings.self,
                                             from: Data(#"{"brightness": 70, "sleepAfterSeconds": 60, "appearance": "sepia"}"#.utf8))
        #expect(newer.appearance == .dark)
    }

    @Test @MainActor func theScreenGoesOffAndOnAtOnceAndNothingIsKept() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let service = DeckDisplaySettingsService(root: root, registry: registry)
        let deck = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        func power() -> [Bool] {
            deck.received.compactMap { if case .screenPower(let p) = $0.body { p.on } else { nil } }
        }
        // No deck: nothing to send to.
        service.setScreen(on: false, for: deck.deviceId)
        _ = deck.connect(registry, kind: .usb)
        #expect(await eventually { registry.devices.count == 1 })
        service.setScreen(on: false, for: deck.deviceId)
        service.setScreen(on: true, for: deck.deviceId)
        #expect(await eventually { power() == [false, true] })
        #expect(service.stored.isEmpty)
        #expect(!FileManager.default.fileExists(atPath: root.appending(path: "deck-settings.json").path))
    }

    @Test func valuesStayInTheDecksRange() {
        #expect(DeckDisplaySettings(brightness: 0, sleepAfterSeconds: -5) == DeckDisplaySettings(brightness: 5, sleepAfterSeconds: 0))
        #expect(DeckDisplaySettings(brightness: 300, sleepAfterSeconds: 999_999).brightness == 100)
    }

    @Test @MainActor func aDamagedFileIsIgnored() throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        try Data("{not json".utf8).write(to: root.appending(path: "deck-settings.json"))
        let service = DeckDisplaySettingsService(root: root, registry: DeviceRegistry(identity: testIdentity, autoTick: false))
        #expect(service.stored.isEmpty)
    }
}
