import Foundation

/// Asks GitHub for the newest DeckPult release, only when the user presses "Check for Updates". Nothing else is sent
/// than the request itself; the release page link is built here, never taken from the answer.
public enum UpdateCheck {
    public enum Result: Equatable, Sendable {
        case upToDate(latest: String)
        case available(version: String, page: URL)
        /// The project has published no release yet.
        case noRelease
        case failed
    }

    /// Answer body and HTTP status.
    public typealias Fetch = @Sendable (URL) async throws -> (Data, Int)

    public static let latestURL = URL(string: "https://api.github.com/repos/OlehDemishev/DeckPult/releases/latest")!
    /// How the file for this kind of Mac ends (scripts/release-mac.sh). All parts of DeckPult share the releases (D-005), so
    /// one may come without it.
    static let fileSuffix = "-mac-arm64.dmg"
    static let releasePage = "https://github.com/OlehDemishev/DeckPult/releases/tag/"

    public static func check(current: String, fetch: Fetch = download) async -> Result {
        guard let (data, status) = try? await fetch(latestURL) else { return .failed }
        if status == 404 { return .noRelease }
        guard status == 200,
              let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let tag = object["tag_name"] as? String, isTag(tag),
              let page = URL(string: releasePage + tag)
        else { return .failed }
        let version = tag.hasPrefix("v") ? String(tag.dropFirst()) : tag
        guard isNewer(version, than: current) else { return .upToDate(latest: version) }
        let files = (object["assets"] as? [[String: Any]] ?? []).compactMap { $0["name"] as? String }
        guard files.contains(where: { $0.hasSuffix(fileSuffix) }) else { return .upToDate(latest: current) }
        return .available(version: version, page: page)
    }

    /// "v1.2.3", "1.2", "1.2.3-beta.1".
    static func isTag(_ tag: String) -> Bool {
        tag.count <= 40 && tag.range(of: #"^v?\d+(\.\d+){0,2}(-[0-9A-Za-z.]+)?$"#, options: .regularExpression) != nil
    }

    /// By the numbers before any "-"; on equal numbers a version without a suffix is the newer one ("1.0" > "1.0-beta").
    static func isNewer(_ candidate: String, than current: String) -> Bool {
        func parts(_ v: String) -> (numbers: [Int], suffix: Bool) {
            let split = v.split(separator: "-", maxSplits: 1)
            let numbers = (split.first ?? "").split(separator: ".").map { Int($0) ?? 0 }
            return (numbers + Array(repeating: 0, count: max(0, 3 - numbers.count)), split.count > 1)
        }
        let a = parts(candidate), b = parts(current)
        if a.numbers != b.numbers { return a.numbers.lexicographicallyPrecedes(b.numbers) == false }
        return b.suffix && !a.suffix
    }

    public static func download(_ url: URL) async throws -> (Data, Int) {
        let session = URLSession(configuration: .ephemeral)
        defer { session.finishTasksAndInvalidate() }
        var request = URLRequest(url: url, timeoutInterval: 20)
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        let (data, response) = try await session.data(for: request)
        return (data, (response as? HTTPURLResponse)?.statusCode ?? 0)
    }
}
