import DeckPultCore
import Foundation

/// The texts of `i18n/`, in the language the computer chose for the deck, else the device's.
@MainActor
struct Texts {
    struct Calendar: Equatable {
        /// January first.
        var months: [String]
        /// Monday first.
        var weekdays: [String]
    }

    private static let catalogs = (try? Strings.bundledCatalogs()) ?? [:]
    private let strings: Strings
    let calendar: Calendar

    init(language: String?) {
        strings = Strings(catalogs: Self.catalogs, preferredLanguages: (language.map { [$0] } ?? []) + Locale.preferredLanguages)
        let list = { [strings] (key: String) in strings[key].split(separator: ",").map(String.init) }
        let months = list("deck.calendar.months_1") + list("deck.calendar.months_2")
        let weekdays = list("deck.calendar.weekdays")
        calendar = Calendar(months: months.count == 12 ? months : Array(repeating: "", count: 12),
                            weekdays: weekdays.count == 7 ? weekdays : Array(repeating: "", count: 7))
    }

    subscript(_ key: String, _ args: [String: String] = [:]) -> String { strings[key, args] }
}
