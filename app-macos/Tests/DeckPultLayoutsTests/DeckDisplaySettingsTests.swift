import DeckPultLayouts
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
