import DeckPultProtocol
import Foundation
import os

/// The place whose weather the decks show. Chosen by the user; the Mac's own location is never read.
public struct WeatherCity: Codable, Equatable, Sendable, Hashable {
    public var name: String
    public var region: String
    public var latitude: Double
    public var longitude: Double

    public init(name: String, region: String, latitude: Double, longitude: Double) {
        self.name = name
        self.region = region
        self.latitude = latitude
        self.longitude = longitude
    }
}

/// One field of the weather panel (docs/ARCHITECTURE.md, "Panels"): ready-made texts and the name of a sign.
public struct WeatherField: Equatable, Sendable {
    public var key: String
    public var label = ""
    public var value = ""
    public var icon = ""
}

/// Weather for the panel that a swipe down opens on a deck (D-052), from Open-Meteo (open-meteo.com: no account, no key).
/// The service learns the typed city name and then the coordinates of the chosen city, nothing else.
@MainActor
public final class WeatherService {
    public static let page = "@weather"
    static let hours = 5
    static let refreshAfter: TimeInterval = 30 * 60
    static let retryAfter: TimeInterval = 5 * 60

    public typealias Fetch = @Sendable (URL) async throws -> Data
    public typealias Text = @MainActor (String, [String: String]) -> String

    public private(set) var city: WeatherCity?
    /// What the decks show; empty until the first answer.
    public private(set) var report: [WeatherField] = []
    public var onChange: (@MainActor () -> Void)?

    private let file: URL
    private let fetch: Fetch
    private let text: Text
    private let language: String
    private let locale: Locale
    private var loop: Task<Void, Never>?
    private var updatedAt: Date?

    private static let log = Logger(subsystem: "org.deckpult.app", category: "weather")

    public init(root: URL, language: String, locale: Locale = .current, text: @escaping Text,
                fetch: @escaping Fetch = WeatherService.download) {
        file = root.appending(path: "weather.json")
        self.language = language
        self.locale = locale
        self.text = text
        self.fetch = fetch
        city = (try? Data(contentsOf: file)).flatMap { try? JSONDecoder().decode(WeatherCity.self, from: $0) }
    }

    public nonisolated static func download(_ url: URL) async throws -> Data {
        // Nothing kept on disk, no cookies; the default user agent names only the app and the system.
        let session = URLSession(configuration: .ephemeral)
        defer { session.finishTasksAndInvalidate() }
        let (data, response) = try await session.data(for: URLRequest(url: url, timeoutInterval: 20))
        guard (response as? HTTPURLResponse)?.statusCode == 200 else { throw URLError(.badServerResponse) }
        return data
    }

    public func start() {
        guard loop == nil, city != nil else { return }
        loop = Task { [weak self] in
            while !Task.isCancelled {
                guard let ok = await self?.refresh() else { return }
                try? await Task.sleep(for: .seconds(ok ? Self.refreshAfter : Self.retryAfter))
            }
        }
    }

    public func stop() {
        loop?.cancel()
        loop = nil
    }

    /// After sleep: the timer stood still meanwhile.
    public func systemDidWake() {
        guard loop != nil, updatedAt.map({ Date().timeIntervalSince($0) >= Self.refreshAfter }) ?? true else { return }
        stop()
        start()
    }

    /// Cities called `name`, the biggest match first.
    public func search(_ name: String) async throws -> [WeatherCity] {
        struct Answer: Decodable {
            struct Place: Decodable {
                var name: String
                var latitude, longitude: Double
                var admin1, country: String?
            }
            var results: [Place]?
        }
        let data = try await fetch(Self.url("geocoding-api.open-meteo.com", "/v1/search",
                                            ["name": name, "count": "8", "language": language]))
        return (try JSONDecoder().decode(Answer.self, from: data).results ?? []).map { place in
            let region = [place.admin1, place.country].compactMap { $0 }.filter { !$0.isEmpty && $0 != place.name }
            return WeatherCity(name: place.name, region: region.joined(separator: ", "),
                               latitude: place.latitude, longitude: place.longitude)
        }
    }

    /// Nil turns the weather off and clears it on the decks.
    public func setCity(_ new: WeatherCity?) throws {
        if let new {
            try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
            try JSONEncoder().encode(new).write(to: file, options: .atomic)
        } else if FileManager.default.fileExists(atPath: file.path) {
            try FileManager.default.removeItem(at: file)
        }
        stop()
        city = new
        updatedAt = nil
        // Not the old city's weather under the new choice.
        report = [WeatherField(key: "now"), WeatherField(key: "time")]
        onChange?()
        start()
    }

    /// Asks once. False if there was no usable answer; the decks then keep what they have, with its time.
    @discardableResult
    public func refresh() async -> Bool {
        guard let city else { return false }
        do {
            let fahrenheit = locale.measurementSystem == .us
            let data = try await fetch(Self.url("api.open-meteo.com", "/v1/forecast", [
                "latitude": String(format: "%.2f", city.latitude), "longitude": String(format: "%.2f", city.longitude),
                "current": "temperature_2m,apparent_temperature,weather_code,wind_speed_10m,is_day",
                "hourly": "temperature_2m,weather_code,is_day", "forecast_hours": String(Self.hours + 1),
                "daily": "weather_code,temperature_2m_max,temperature_2m_min", "forecast_days": "2",
                "timezone": "auto", "timeformat": "unixtime",
                "temperature_unit": fahrenheit ? "fahrenheit" : "celsius",
                "wind_speed_unit": locale.measurementSystem == .metric ? "kmh" : "mph",
            ]))
            let forecast = try JSONDecoder().decode(Forecast.self, from: data)
            // The city may have changed while the answer was on its way.
            guard !Task.isCancelled, city == self.city else { return false }
            updatedAt = Date()
            report = fields(forecast, city: city, now: updatedAt!)
            onChange?()
            return true
        } catch {
            if !Task.isCancelled { Self.log.error("no weather: \(String(describing: error), privacy: .public)") }
            return false
        }
    }

    static func url(_ host: String, _ path: String, _ query: [String: String]) -> URL {
        var parts = URLComponents()
        parts.scheme = "https"
        parts.host = host
        parts.path = path
        parts.queryItems = query.sorted { $0.key < $1.key }.map { URLQueryItem(name: $0.key, value: $0.value) }
        return parts.url!
    }

    // MARK: - From the answer to the panel

    struct Forecast: Decodable {
        struct Current: Decodable {
            var temperature_2m, apparent_temperature, wind_speed_10m: Double
            var weather_code, is_day: Int
        }
        struct Hourly: Decodable {
            var time: [Double]
            var temperature_2m: [Double]
            var weather_code, is_day: [Int]
        }
        struct Daily: Decodable {
            var weather_code: [Int]
            var temperature_2m_max, temperature_2m_min: [Double]
        }
        var utc_offset_seconds: Int
        var current: Current
        var hourly: Hourly
        var daily: Daily
    }

    private func fields(_ f: Forecast, city: WeatherCity, now: Date) -> [WeatherField] {
        let speed = text(locale.measurementSystem == .metric ? "weather.kmh" : "weather.mph",
                         ["speed": String(Int(f.current.wind_speed_10m.rounded()))])
        var out = [
            WeatherField(key: "now", label: city.name, value: Self.degrees(f.current.temperature_2m),
                         icon: Self.icon(f.current.weather_code, day: f.current.is_day != 0)),
            WeatherField(key: "text", label: text(Self.textKey(f.current.weather_code), [:])),
            WeatherField(key: "feel", label: text("weather.feels_like", [
                "temperature": Self.degrees(f.current.apparent_temperature), "wind": speed,
            ])),
        ]
        // The first hour is the current one. Times are those of the city.
        let h = f.hourly, count = min(h.time.count, h.temperature_2m.count, h.weather_code.count, h.is_day.count)
        for i in 1...Self.hours {
            var field = WeatherField(key: "h\(i)")
            if i < count {
                field.label = clock(Date(timeIntervalSince1970: h.time[i]), minutes: false,
                                    zone: TimeZone(secondsFromGMT: f.utc_offset_seconds) ?? .current)
                field.value = Self.degrees(h.temperature_2m[i])
                field.icon = Self.icon(h.weather_code[i], day: h.is_day[i] != 0)
            }
            out.append(field)
        }
        var tomorrow = WeatherField(key: "tomorrow", label: text("weather.tomorrow", [:]))
        let d = f.daily
        if min(d.weather_code.count, d.temperature_2m_min.count, d.temperature_2m_max.count) > 1 {
            tomorrow.value = "\(Self.degrees(d.temperature_2m_min[1])) – \(Self.degrees(d.temperature_2m_max[1]))"
            tomorrow.icon = Self.icon(d.weather_code[1], day: true)
        }
        out.append(tomorrow)
        // Last: it tells the deck that the report is complete.
        out.append(WeatherField(key: "time", label: text("weather.updated", ["time": clock(now, minutes: true, zone: .current)])))
        return out
    }

    /// "15" or "3 PM"; with minutes "15:04" or "3:04 PM".
    private func clock(_ date: Date, minutes: Bool, zone: TimeZone) -> String {
        let twelve = DateFormatter.dateFormat(fromTemplate: "j", options: 0, locale: locale)?.contains("a") ?? false
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.timeZone = zone
        formatter.dateFormat = twelve ? (minutes ? "h:mm a" : "h a") : (minutes ? "HH:mm" : "HH")
        return formatter.string(from: date)
    }

    static func degrees(_ value: Double) -> String { "\(Int(value.rounded()))°" }

    /// WMO weather codes, as listed in Open-Meteo's documentation.
    static func icon(_ code: Int, day: Bool) -> String {
        switch code {
        case 0, 1: day ? "clear" : "night"
        case 2: day ? "partly" : "partly_night"
        case 45, 48: "fog"
        case 51...67, 80...82: "rain"
        case 71...77, 85, 86: "snow"
        case 95...99: "storm"
        default: "cloud"
        }
    }

    static func textKey(_ code: Int) -> String {
        switch code {
        case 0: "weather.clear"
        case 1: "weather.mostly_clear"
        case 2: "weather.partly_cloudy"
        case 45, 48: "weather.fog"
        case 51...57: "weather.drizzle"
        case 65, 67, 82: "weather.heavy_rain"
        case 61...66, 80, 81: "weather.rain"
        case 71...77, 85, 86: "weather.snow"
        case 95...99: "weather.storm"
        default: "weather.cloudy"
        }
    }

    static func updates(for report: [WeatherField]) -> [DPTileUpdate] {
        report.map { field in
            .with {
                $0.pageID = page
                $0.keyID = field.key
                $0.label = field.label
                $0.valueText = field.value
                $0.iconID = field.icon
            }
        }
    }
}
