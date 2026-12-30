import CryptoKit
import Foundation

/// The server half of the WebSocket opening handshake (RFC 6455 §4.2), with DeckPult's rules on top.
///
/// Network.framework's own WebSocket server shows a request's headers to `setClientRequestHandler`, but not its path,
/// and not which connection the request belongs to. docs/LINK.md requires refusing other paths, so the app reads
/// the HTTP request itself on a plain TCP connection and frames the messages with `WebSocketFrameParser`.
public enum WebSocketUpgrade {
    /// The only path decks connect to.
    public static let path = "/deck"
    /// A request longer than this is refused.
    public static let maxRequestSize = 8 * 1024

    public enum Rejection: Error, Sendable, Equatable {
        /// The request comes from a web page (it carries an `Origin` header) other than the web deck of this server.
        case origin
        /// Another path than `/deck`.
        case wrongPath
        /// Not a valid WebSocket upgrade request.
        case badRequest

        var statusLine: String {
            switch self {
            case .origin: "HTTP/1.1 403 Forbidden"
            case .wrongPath: "HTTP/1.1 404 Not Found"
            case .badRequest: "HTTP/1.1 400 Bad Request"
            }
        }

        /// A minimal response that tells the client no, then the server closes the connection.
        public var response: Data {
            Data("\(statusLine)\r\nContent-Length: 0\r\nConnection: close\r\n\r\n".utf8)
        }
    }

    public enum Result: Sendable, Equatable {
        /// More bytes are needed.
        case incomplete
        /// A request for a file of the web deck's page (only with `webDeck`).
        case page(path: String)
        /// Accept: send `response`, then everything after `consumed` bytes is WebSocket data.
        case accept(response: Data, consumed: Int)
        case reject(Rejection)
    }

    /// Looks at the bytes received so far.
    /// - Parameter webDeck: this server also hands out the web deck (D-091): plain requests ask for its files, and its page
    ///   may connect.
    public static func evaluate(_ buffer: Data, webDeck: Bool = false) -> Result {
        let bytes = [UInt8](buffer)
        guard let end = headerEnd(bytes) else {
            return bytes.count > maxRequestSize ? .reject(.badRequest) : .incomplete
        }
        guard end <= maxRequestSize, let text = String(bytes: bytes[..<end], encoding: .utf8) else {
            return .reject(.badRequest)
        }
        var lines = text.components(separatedBy: "\r\n")
        let requestLine = lines.removeFirst().split(separator: " ", omittingEmptySubsequences: false)
        guard requestLine.count == 3, requestLine[0] == "GET", requestLine[2] == "HTTP/1.1" else {
            return .reject(.badRequest)
        }
        var headers: [String: [String]] = [:]
        for line in lines where !line.isEmpty {
            guard let colon = line.firstIndex(of: ":") else { return .reject(.badRequest) }
            let name = line[..<colon].trimmingCharacters(in: .whitespaces).lowercased()
            let value = line[line.index(after: colon)...].trimmingCharacters(in: .whitespaces)
            guard !name.isEmpty else { return .reject(.badRequest) }
            headers[name, default: []].append(value)
        }
        // A browser always sends Origin with a WebSocket request (older drafts used Sec-WebSocket-Origin).
        if headers["origin"] != nil || headers["sec-websocket-origin"] != nil {
            guard webDeck, headers["sec-websocket-origin"] == nil, isOwnPage(origin: headers["origin"], host: headers["host"])
            else { return .reject(.origin) }
        }
        if webDeck, headers["upgrade"] == nil, requestLine[1] != path {
            guard headers["host"]?.count == 1, isLocal(host: headers["host"]![0]) else { return .reject(.badRequest) }
            return .page(path: String(requestLine[1]))
        }
        guard requestLine[1] == path else { return .reject(.wrongPath) }

        func single(_ name: String) -> String? {
            guard let values = headers[name], values.count == 1 else { return nil }
            return values[0]
        }
        func tokens(_ name: String) -> Set<String> {
            Set((headers[name] ?? []).flatMap { $0.split(separator: ",") }
                .map { $0.trimmingCharacters(in: .whitespaces).lowercased() })
        }
        guard headers["host"]?.count == 1,
              tokens("upgrade").contains("websocket"),
              tokens("connection").contains("upgrade"),
              single("sec-websocket-version") == "13",
              let key = single("sec-websocket-key"),
              let decoded = Data(base64Encoded: key), decoded.count == 16
        else { return .reject(.badRequest) }

        let response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            + "Sec-WebSocket-Accept: \(acceptValue(for: key))\r\n\r\n"
        return .accept(response: Data(response.utf8), consumed: end + 4)
    }

    /// The page this very server handed out: the same host and port.
    private static func isOwnPage(origin: [String]?, host: [String]?) -> Bool {
        guard let origin, let host, origin.count == 1, host.count == 1, isLocal(host: host[0]) else { return false }
        return origin[0].lowercased() == "http://\(host[0].lowercased())"
    }

    /// An IPv4 address or a name of the local network. Any other name could be a web site that points to this computer
    /// ("DNS rebinding").
    static func isLocal(host: String) -> Bool {
        let parts = host.lowercased().split(separator: ":", omittingEmptySubsequences: false)
        guard let name = parts.first, parts.count <= 2, parts.count == 1 || UInt16(parts[1]) != nil else { return false }
        if name == "localhost" || (name.hasSuffix(".local") && name.count > 6) { return true }
        let numbers = name.split(separator: ".", omittingEmptySubsequences: false)
        return numbers.count == 4 && numbers.allSatisfy { UInt8($0) != nil }
    }

    /// `Sec-WebSocket-Accept` for a `Sec-WebSocket-Key` (RFC 6455 §4.2.2).
    public static func acceptValue(for key: String) -> String {
        let digest = Insecure.SHA1.hash(data: Data((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").utf8))
        return Data(digest).base64EncodedString()
    }

    /// Index of the blank line that ends the header block ("\r\n\r\n" starts there).
    private static func headerEnd(_ bytes: [UInt8]) -> Int? {
        guard bytes.count >= 4 else { return nil }
        for i in 0...(bytes.count - 4) where bytes[i] == 13 && bytes[i + 1] == 10 && bytes[i + 2] == 13 && bytes[i + 3] == 10 {
            return i
        }
        return nil
    }
}

/// Incremental parser for frames a client sends (RFC 6455 §5): masked, possibly fragmented.
///
/// A message longer than `maxMessageSize` is refused as soon as a frame header announces it, before any of it is
/// buffered.
public struct WebSocketFrameParser: Sendable {
    public enum Message: Sendable, Equatable {
        case binary(Data)
        case text
        case ping(Data)
        case pong
        case close
    }

    public enum Failure: Error, Sendable, Equatable {
        case tooLarge
        case unmasked
        case protocolError
    }

    public let maxMessageSize: Int
    private var buffer = Data()
    private var fragments = Data()
    private var fragmentOpcode: UInt8?

    public init(maxMessageSize: Int) {
        self.maxMessageSize = maxMessageSize
    }

    /// Bytes buffered (for tests).
    public var buffered: Int { buffer.count + fragments.count }

    /// Adds received bytes and returns every message they complete.
    public mutating func feed(_ data: Data) throws(Failure) -> [Message] {
        buffer.append(data)
        var messages: [Message] = []
        while let message = try nextMessage() { messages.append(message) }
        if buffer.isEmpty { buffer = Data() }
        return messages
    }

    private mutating func nextMessage() throws(Failure) -> Message? {
        while true {
            let bytes = buffer
            guard bytes.count >= 2 else { return nil }
            let start = bytes.startIndex
            let b0 = bytes[start], b1 = bytes[start + 1]
            let fin = b0 & 0x80 != 0
            let opcode = b0 & 0x0F
            guard b0 & 0x70 == 0 else { throw .protocolError }  // no extensions negotiated
            guard b1 & 0x80 != 0 else { throw .unmasked }
            var length = UInt64(b1 & 0x7F)
            var offset = 2
            if length == 126 {
                guard bytes.count >= 4 else { return nil }
                length = UInt64(bytes[start + 2]) << 8 | UInt64(bytes[start + 3])
                offset = 4
            } else if length == 127 {
                guard bytes.count >= 10 else { return nil }
                length = (0..<8).reduce(UInt64(0)) { $0 << 8 | UInt64(bytes[start + 2 + $1]) }
                offset = 10
            }
            let isControl = opcode & 0x08 != 0
            if isControl {
                guard fin, length <= 125 else { throw .protocolError }
            } else {
                guard length <= UInt64(maxMessageSize - fragments.count) else { throw .tooLarge }
            }
            let total = offset + 4 + Int(length)
            guard bytes.count >= total else { return nil }

            let mask = [UInt8](bytes[(start + offset)..<(start + offset + 4)])
            var payload = [UInt8](bytes[(start + offset + 4)..<(start + total)])
            for i in payload.indices { payload[i] ^= mask[i & 3] }
            buffer.removeFirst(total)

            switch opcode {
            case 0x0:  // continuation
                guard let first = fragmentOpcode else { throw .protocolError }
                fragments.append(contentsOf: payload)
                if fin {
                    fragmentOpcode = nil
                    let data = fragments
                    fragments = Data()
                    return first == 0x2 ? .binary(data) : .text
                }
            case 0x1, 0x2:
                guard fragmentOpcode == nil else { throw .protocolError }
                if fin { return opcode == 0x2 ? .binary(Data(payload)) : .text }
                fragmentOpcode = opcode
                fragments = Data(payload)
            case 0x8:
                return .close
            case 0x9:
                return .ping(Data(payload))
            case 0xA:
                return .pong
            default:
                throw .protocolError
            }
        }
    }
}

/// Frames the server sends: unmasked, never fragmented.
public enum WebSocketFrame {
    public static func binary(_ payload: Data) -> Data { frame(opcode: 0x2, payload) }
    public static func pong(_ payload: Data) -> Data { frame(opcode: 0xA, payload) }
    public static func close() -> Data { frame(opcode: 0x8, Data()) }

    static func frame(opcode: UInt8, _ payload: Data, mask: [UInt8]? = nil) -> Data {
        var out = Data([0x80 | opcode])
        let maskBit: UInt8 = mask == nil ? 0 : 0x80
        switch payload.count {
        case ..<126:
            out.append(maskBit | UInt8(payload.count))
        case ..<65_536:
            out.append(maskBit | 126)
            out.append(UInt8(payload.count >> 8))
            out.append(UInt8(payload.count & 0xFF))
        default:
            out.append(maskBit | 127)
            for shift in stride(from: 56, through: 0, by: -8) { out.append(UInt8((UInt64(payload.count) >> UInt64(shift)) & 0xFF)) }
        }
        if let mask {
            out.append(contentsOf: mask)
            out.append(contentsOf: payload.enumerated().map { $0.element ^ mask[$0.offset & 3] })
        } else {
            out.append(payload)
        }
        return out
    }
}
