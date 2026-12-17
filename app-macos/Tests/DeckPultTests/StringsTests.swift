import Foundation
import Testing

@testable import DeckPultCore

@Suite struct StringsTests {
    let catalogs: [String: [String: String]] = [
        "en": ["hello": "Hello", "connected": "Connected to {host}", "only.en": "English only"],
        "de": ["hello": "Hallo", "connected": "Verbunden mit {host}"],
        "uk": ["hello": "Привіт"],
    ]

    @Test func picksFirstAvailablePreferredLanguage() {
        #expect(Strings(catalogs: catalogs, preferredLanguages: ["fr-FR", "uk-UA", "de"]).language == "uk")
        #expect(Strings(catalogs: catalogs, preferredLanguages: ["de_AT"]).language == "de")
        #expect(Strings(catalogs: catalogs, preferredLanguages: ["DE"]).language == "de")
    }

    @Test func fallsBackToEnglishLanguage() {
        #expect(Strings(catalogs: catalogs, preferredLanguages: ["fr-FR", "ja"]).language == "en")
        #expect(Strings(catalogs: catalogs, preferredLanguages: []).language == "en")
    }

    @Test func looksUpInChosenLanguage() {
        #expect(Strings(catalogs: catalogs, preferredLanguages: ["de-DE"])["hello"] == "Hallo")
    }

    @Test func missingKeyFallsBackToEnglishThenKey() {
        let uk = Strings(catalogs: catalogs, preferredLanguages: ["uk"])
        #expect(uk["only.en"] == "English only")
        #expect(uk["no.such.key"] == "no.such.key")
    }

    @Test func substitutesPlaceholders() {
        let de = Strings(catalogs: catalogs, preferredLanguages: ["de"])
        #expect(de["connected", ["host": "Mac mini"]] == "Verbunden mit Mac mini")
        #expect(de["connected"] == "Verbunden mit {host}")
        #expect(Strings.substitute("{a} and {b}", ["a": "{b}", "b": "2"]) == "{b} and 2")
        #expect(Strings.substitute("open { brace", ["x": "1"]) == "open { brace")
    }

    @Test func bundledCatalogsContainMenuStrings() throws {
        let bundled = try Strings.bundledCatalogs()
        #expect(Set(bundled.keys).isSuperset(of: ["en", "de", "uk"]))
        let english = Set(try #require(bundled["en"]).keys)
        #expect(english.isSuperset(of: ["app.name", "menu.no_device", "menu.quit"]))
    }
}
