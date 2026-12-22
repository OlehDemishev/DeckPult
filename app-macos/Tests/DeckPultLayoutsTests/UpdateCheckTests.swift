@testable import DeckPultLayouts
import Foundation
import Testing

@Suite("Update check")
struct UpdateCheckTests {
    private func answer(_ status: Int, _ body: String) -> UpdateCheck.Fetch {
        { _ in (Data(body.utf8), status) }
    }

    @Test func comparesVersions() {
        #expect(UpdateCheck.isNewer("1.0.0", than: "0.0.0-dev"))
        #expect(UpdateCheck.isNewer("1.10", than: "1.9.9"))
        #expect(UpdateCheck.isNewer("1.0.0", than: "1.0.0-beta.2"))
        #expect(!UpdateCheck.isNewer("1.0.0-beta.2", than: "1.0.0"))
        #expect(!UpdateCheck.isNewer("1.0", than: "1.0.0"))
        #expect(!UpdateCheck.isNewer("0.9", than: "1.0"))
    }

    @Test func readsTheAnswer() async {
        #expect(await UpdateCheck.check(current: "0.0.0-dev", fetch: answer(404, "{}")) == .noRelease)
        #expect(await UpdateCheck.check(current: "1.0.0", fetch: answer(200, #"{"tag_name":"v1.0.0"}"#)) == .upToDate(latest: "1.0.0"))
        #expect(await UpdateCheck.check(current: "1.0.0", fetch: answer(200, #"{"tag_name":"v1.2.0","html_url":"https://evil.example","assets":[{"name":"DeckPult-1.2.0-mac-arm64.dmg"}]}"#))
            == .available(version: "1.2.0", page: URL(string: "https://github.com/OlehDemishev/DeckPult/releases/tag/v1.2.0")!))
        // A newer release without a file for this Mac is no update for it.
        #expect(await UpdateCheck.check(current: "1.0.0", fetch: answer(200, #"{"tag_name":"v1.2.0","assets":[{"name":"DeckPult-1.2.0-win-x64.zip"}]}"#))
            == .upToDate(latest: "1.0.0"))
        #expect(await UpdateCheck.check(current: "1.0.0", fetch: answer(200, #"{"tag_name":"../../x"}"#)) == .failed)
        #expect(await UpdateCheck.check(current: "1.0.0", fetch: answer(500, "")) == .failed)
        #expect(await UpdateCheck.check(current: "1.0.0", fetch: { _ in throw URLError(.notConnectedToInternet) }) == .failed)
    }

    @Test func looksForTheFileTheReleaseScriptMakes() throws {
        let script = URL(filePath: #filePath).deletingLastPathComponent().appending(path: "../../../scripts/release-mac.sh")
        #expect(try String(contentsOf: script, encoding: .utf8).contains("DeckPult-$VERSION\(UpdateCheck.fileSuffix)"))
    }
}
