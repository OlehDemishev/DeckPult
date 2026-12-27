import Foundation

/// The editor's files, served under `deckpult://editor/` (docs/EDITOR.md, "App side"). Resolves request URLs to files
/// inside one folder and nowhere else; WebKit-free so it can be tested directly.
public struct EditorFiles: Sendable {
    public static let scheme = "deckpult"
    public static let host = "editor"
    public static let startURL = URL(string: "deckpult://editor/index.html")!

    /// The folder with `index.html`; nil when the editor is not part of the build.
    public let root: URL?
    /// Shown instead of the editor when `root` is nil (localised by the caller).
    public let missingTitle: String
    public let missingMessage: String

    public init(root: URL?, missingTitle: String, missingMessage: String) {
        if let root, FileManager.default.fileExists(atPath: root.appending(path: "index.html").path) {
            self.root = root.resolvingSymlinksInPath().standardizedFileURL
        } else {
            self.root = nil
        }
        self.missingTitle = missingTitle
        self.missingMessage = missingMessage
    }

    /// The copy of `editor/dist` in this module's resources (put there by the BundleEditor plugin), if it was built.
    public static func bundledRoot() -> URL? {
        Bundle.module.resourceURL?.appending(path: "Editor", directoryHint: .isDirectory)
    }

    /// The copy of `deck-web/dist` beside it: the page of the web deck (`WebDeckFiles`).
    public static func bundledWebDeck() -> URL? {
        Bundle.module.resourceURL?.appending(path: "WebDeck", directoryHint: .isDirectory)
    }

    public struct Response: Sendable, Equatable {
        public var status: Int
        public var mimeType: String
        public var body: Data
    }

    /// The content policy sent with every response, on top of the one in the editor's `index.html`: nothing from the
    /// network, no plug-ins, no forms that leave the page.
    public static let contentSecurityPolicy = [
        "default-src 'self'", "script-src 'self'", "style-src 'self' 'unsafe-inline'", "img-src 'self' data: blob:",
        "font-src 'self' data:", "connect-src 'self'", "media-src 'self' data: blob:", "worker-src 'self' blob:",
        "frame-src 'self'", "object-src 'none'", "base-uri 'none'", "form-action 'none'",
    ].joined(separator: "; ")

    /// Answers a request. Anything that is not a plain file inside `root` is 404.
    public func response(for url: URL, method: String = "GET") -> Response {
        guard method == "GET" || method == "HEAD" else { return Self.status(405) }
        guard let segments = Self.segments(of: url) else { return Self.status(404) }
        guard let root else {
            if segments == ["index.html"] { return missingPage() }
            return Self.status(404)
        }
        var file = root
        for segment in segments { file.append(path: segment, directoryHint: .notDirectory) }
        let resolved = file.resolvingSymlinksInPath().standardizedFileURL
        guard resolved.path.hasPrefix(root.path + "/"),
              (try? resolved.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true,
              let data = try? Data(contentsOf: resolved)
        else { return Self.status(404) }
        return Response(status: 200, mimeType: Self.mimeType(forExtension: resolved.pathExtension), body: data)
    }

    /// The path of a `deckpult://editor/...` URL as decoded segments; nil for another origin or a segment that could
    /// leave the folder or name a hidden file. "/" is `index.html`.
    static func segments(of url: URL) -> [String]? {
        guard let components = URLComponents(url: url, resolvingAgainstBaseURL: false),
              components.scheme?.lowercased() == scheme, components.host?.lowercased() == host,
              components.port == nil, components.user == nil, components.password == nil
        else { return nil }
        var raw = components.percentEncodedPath.split(separator: "/", omittingEmptySubsequences: false).map(String.init)
        if raw.first == "" { raw.removeFirst() }
        if raw.isEmpty || raw.last == "" { raw = raw.filter { !$0.isEmpty } + ["index.html"] }
        var segments: [String] = []
        for piece in raw {
            guard let segment = piece.removingPercentEncoding, !segment.isEmpty, !segment.hasPrefix("."),
                  !segment.contains("/"), !segment.contains("\\"), !segment.contains("\0")
            else { return nil }
            segments.append(segment)
        }
        return segments
    }

    static let mimeTypes: [String: String] = [
        "html": "text/html", "htm": "text/html", "js": "text/javascript", "mjs": "text/javascript", "css": "text/css",
        "json": "application/json", "map": "application/json", "svg": "image/svg+xml", "png": "image/png",
        "jpg": "image/jpeg", "jpeg": "image/jpeg", "gif": "image/gif", "webp": "image/webp", "ico": "image/x-icon",
        "woff": "font/woff", "woff2": "font/woff2", "ttf": "font/ttf", "otf": "font/otf", "wasm": "application/wasm",
        "txt": "text/plain", "webmanifest": "application/manifest+json",
    ]

    public static func mimeType(forExtension ext: String) -> String {
        mimeTypes[ext.lowercased()] ?? "application/octet-stream"
    }

    /// Text types get an explicit charset.
    public static func contentType(for mimeType: String) -> String {
        mimeType.hasPrefix("text/") || mimeType == "application/json" || mimeType == "image/svg+xml"
            || mimeType == "application/manifest+json"
            ? "\(mimeType); charset=utf-8" : mimeType
    }

    private static func status(_ code: Int) -> Response {
        Response(status: code, mimeType: "text/plain", body: Data())
    }

    private func missingPage() -> Response {
        let html = """
            <!doctype html><html><head><meta charset="utf-8"><meta name="color-scheme" content="light dark">\
            <title>\(Self.escape(missingTitle))</title><style>body{font:15px -apple-system,sans-serif;margin:3rem;\
            max-width:36rem}</style></head><body><h1>\(Self.escape(missingTitle))</h1><p>\(Self.escape(missingMessage))</p>\
            </body></html>
            """
        return Response(status: 200, mimeType: "text/html", body: Data(html.utf8))
    }

    static func escape(_ text: String) -> String {
        text.replacingOccurrences(of: "&", with: "&amp;").replacingOccurrences(of: "<", with: "&lt;")
            .replacingOccurrences(of: ">", with: "&gt;").replacingOccurrences(of: "\"", with: "&quot;")
    }
}
