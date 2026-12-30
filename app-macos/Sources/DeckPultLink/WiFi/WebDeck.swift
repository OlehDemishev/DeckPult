import Foundation
import SystemConfiguration

/// The files of the web deck (`deck-web/dist`), read once. Only these paths exist: a request never reaches the disk.
public struct WebDeckFiles: Sendable {
    public struct File: Sendable, Equatable {
        public var contentType: String
        public var body: Data
    }

    private let files: [String: File]

    public init(files: [String: File]) { self.files = files }

    /// Nil without a build of the web deck in `folder`.
    public init?(folder: URL?) {
        guard let folder, let names = FileManager.default.subpaths(atPath: folder.path) else { return nil }
        var files: [String: File] = [:]
        for name in names {
            guard let type = Self.types[(name as NSString).pathExtension],
                  let body = try? Data(contentsOf: folder.appending(path: name))
            else { continue }
            files["/" + name] = File(contentType: type, body: body)
        }
        guard files["/index.html"] != nil else { return nil }
        self.files = files
    }

    private static let types = [
        "html": "text/html; charset=utf-8", "js": "text/javascript; charset=utf-8", "css": "text/css; charset=utf-8",
        "woff2": "font/woff2", "png": "image/png", "txt": "text/plain; charset=utf-8",
    ]

    static let contentSecurityPolicy = "default-src 'none'; script-src 'self'; style-src 'self' 'unsafe-inline'; "
        + "img-src 'self' data: blob:; font-src 'self'; connect-src 'self' ws:; base-uri 'none'; form-action 'none'; "
        + "frame-ancestors 'none'"

    /// The complete HTTP answer to a request for `path`.
    func response(path: String) -> Data {
        let name = String(path.prefix { $0 != "?" })
        guard let file = files[name == "/" ? "/index.html" : name] else { return WebSocketUpgrade.Rejection.wrongPath.response }
        let head = "HTTP/1.1 200 OK\r\nContent-Type: \(file.contentType)\r\nContent-Length: \(file.body.count)\r\n"
            + "Cache-Control: no-cache\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
            + "Content-Security-Policy: \(Self.contentSecurityPolicy)\r\nConnection: close\r\n\r\n"
        return Data(head.utf8) + file.body
    }
}

/// What a tablet or phone needs to become a deck of this computer: shown as a QR code, never logged.
public struct WebDeckInvitation: Sendable, Equatable {
    /// The board id a web deck gives in its `Hello`.
    public static let boardId = "web-deck"

    public var deviceId: String
    public var port: UInt16
    let key: Data

    /// The key is in the fragment, which a browser does not send: it does not cross the network.
    public func url(host: String) -> String {
        let text = key.base64EncodedString().replacingOccurrences(of: "+", with: "-")
            .replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "=", with: "")
        return "http://\(host):\(port)/#\(deviceId).\(text)"
    }

    /// The part of the address after "#", read back.
    public static func parse(fragment: String) -> (deviceId: String, key: Data)? {
        let parts = fragment.split(separator: ".")
        guard parts.count == 2 else { return nil }
        let text = parts[1].replacingOccurrences(of: "-", with: "+").replacingOccurrences(of: "_", with: "/")
        guard let key = Data(base64Encoded: text + "="), key.count == 32 else { return nil }
        return (String(parts[0]), key)
    }

    /// "dp-02" and ten random hex digits: 02 marks a made-up MAC address, so it never equals a board's.
    static func newDeviceId() -> String {
        "dp-02" + (0..<5).map { _ in String(format: "%02x", UInt8.random(in: 0...255)) }.joined()
    }

    /// This computer's name in the local network ("Mac-mini.local"). It stays when the address changes.
    public static func localName() -> String? {
        (SCDynamicStoreCopyLocalHostName(nil) as String?).map { "\($0).local" }
    }
}
