@testable import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import Foundation
import Testing

/// Answers like Open-Meteo and remembers what it was asked.
private final class FakeMeteo: @unchecked Sendable {
    private let lock = NSLock()
    private var urls: [URL] = []
    private var broken = false
    var asked: [URL] { lock.withLock { urls } }
    func breakDown() { lock.withLock { broken = true } }

    func answer(_ url: URL) throws -> Data {
        let down = lock.withLock { urls.append(url); return broken }
        if down { throw URLError(.notConnectedToInternet) }
        return Data((url.host()!.hasPrefix("geocoding") ? Self.places : Self.forecast).utf8)
    }

    static let places = """
        {"results":[{"name":"Berlin","latitude":52.52437,"longitude":13.41053,"country":"Germany","admin1":"State of Berlin"},
        {"name":"Berlin","latitude":44.46867,"longitude":-71.18508}]}
        """
    // 2026-12-20 14:00 in Berlin.
    static let forecast = """
        {"utc_offset_seconds":3600,
        "current":{"temperature_2m":4.9,"apparent_temperature":-0.3,"weather_code":61,"wind_speed_10m":12.4,"is_day":1},
        "hourly":{"time":[1797771600,1797775200,1797778800,1797782400,1797786000,1797789600],
        "temperature_2m":[4.9,4.4,3.6,2,1,-1.6],"weather_code":[61,2,71,95,45,0],"is_day":[1,1,1,0,0,0]},
        "daily":{"weather_code":[61,3],"temperature_2m_max":[6.4,4.9],"temperature_2m_min":[3.9,-12.6]}}
        """
}

private let berlin = WeatherCity(name: "Berlin", region: "Germany", latitude: 52.52437, longitude: 13.41053)

@MainActor
private func service(_ root: URL, _ meteo: FakeMeteo, locale: String = "de_DE") -> WeatherService {
    WeatherService(root: root, language: "de", locale: Locale(identifier: locale),
                   text: { key, args in ([key] + args.sorted { $0.key < $1.key }.map(\.value)).joined(separator: "|") },
                   fetch: { try meteo.answer($0) })
}

@Suite("Weather")
struct WeatherTests {
    @Test @MainActor func theReportHasEveryFieldOfThePanel() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let meteo = FakeMeteo(), weather = service(root, meteo)
        #expect(await weather.refresh() == false && meteo.asked.isEmpty)  // no city: nobody is asked
        try weather.setCity(berlin)
        defer { weather.stop() }
        #expect(await eventually { weather.report.count == 10 })
        let report = weather.report
        #expect(report.map(\.key) == ["now", "text", "feel", "h1", "h2", "h3", "h4", "h5", "tomorrow", "time"])
        #expect(report[0] == WeatherField(key: "now", label: "Berlin", value: "5°", icon: "rain"))
        #expect(report[1].label == "weather.rain")
        #expect(report[2].label == "weather.feels_like|0°|weather.kmh|12")  // not "-0°"
        #expect(report[3] == WeatherField(key: "h1", label: "15", value: "4°", icon: "partly"))
        #expect(report[3...7].map(\.icon) == ["partly", "snow", "storm", "fog", "night"])
        #expect(report[7].value == "-2°")
        #expect(report[8].value == "-13° – 5°" && report[8].icon == "cloud")
        // Only rounded coordinates leave the Mac, not the name.
        let query = try #require(meteo.asked.first?.query())
        #expect(query.contains("latitude=52.52&") && query.contains("longitude=13.41&") && !query.contains("Berlin"))
        // Every text fits the deck's fields (firmware deck_weather_item_t).
        #expect(report.allSatisfy { $0.label.utf8.count < 48 && $0.value.utf8.count < 24 && $0.icon.utf8.count < 16 })
    }

    @Test @MainActor func americanUnitsAndClock() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let meteo = FakeMeteo(), weather = service(root, meteo, locale: "en_US")
        try weather.setCity(berlin)
        defer { weather.stop() }
        #expect(await eventually { weather.report.count == 10 })
        #expect(weather.report[3].label == "3 PM" && weather.report[2].label.contains("weather.mph"))
        #expect(meteo.asked.first?.query()?.contains("temperature_unit=fahrenheit") == true)
    }

    @Test @MainActor func theCityIsFoundKeptAndForgotten() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let meteo = FakeMeteo(), weather = service(root, meteo)
        let found = try await weather.search("Berlin")
        #expect(found.map(\.region) == ["State of Berlin, Germany", ""])
        try weather.setCity(found[0])
        weather.stop()
        #expect(service(root, meteo).city == found[0])
        try weather.setCity(nil)
        #expect(service(root, meteo).city == nil)
        #expect(weather.report.first == WeatherField(key: "now"))  // clears the panel
    }

    @Test @MainActor func withoutInternetTheLastReportStays() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let meteo = FakeMeteo(), weather = service(root, meteo)
        try weather.setCity(berlin)
        defer { weather.stop() }
        #expect(await eventually { weather.report.count == 10 })
        let before = weather.report
        meteo.breakDown()
        #expect(await weather.refresh() == false && weather.report == before)
    }

    @Test @MainActor func theDeckGetsTheReportWhenItLinks() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let engine = ActionEngine(store: HostActionStore(root: root), registry: registry, executor: NoopHostActionExecutor())
        let weather = service(root, FakeMeteo())
        engine.weather = weather
        engine.start()
        defer { engine.stop(); weather.stop() }
        let deck = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        _ = deck.connect(registry, kind: .usb)
        try weather.setCity(berlin)
        func keys() -> [String] {
            deck.received.compactMap { if case .tileUpdate(let u) = $0.body, u.pageID == "@weather", !u.label.isEmpty { u.keyID } else { nil } }
        }
        #expect(await eventually { keys().last == "time" && keys().contains("h5") })

        let second = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        _ = second.connect(registry, kind: .usb)
        #expect(await eventually {
            second.received.contains { if case .tileUpdate(let u) = $0.body { u.pageID == "@weather" && u.valueText == "5°" } else { false } }
        })
    }
}
