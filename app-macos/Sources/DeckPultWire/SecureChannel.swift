import CryptoKit
import Foundation

/// The Wi-Fi handshake and packet encryption of docs/LINK.md ("Handshake and encryption").
public enum WifiHandshake {
    public static let magic = Data("DPW1".utf8)
    public static let nonceSize = 32
    /// Longest possible deck hello (device id of up to 255 bytes).
    public static let maxDeckHello = 4 + 1 + 255 + nonceSize

    public struct DeckHello: Sendable, Equatable {
        public var deviceId: String
        public var nonce: Data
    }

    /// Parses `"DPW1" | len | device_id | nonce_d`. Nil if anything is off.
    public static func parseDeckHello(_ data: Data) -> DeckHello? {
        let bytes = [UInt8](data)
        guard bytes.count > 5, bytes.count <= maxDeckHello, Data(bytes[0..<4]) == magic else { return nil }
        let length = Int(bytes[4])
        guard length > 0, bytes.count == 5 + length + nonceSize,
              let deviceId = String(bytes: bytes[5..<(5 + length)], encoding: .utf8),
              deviceId.utf8.count == length
        else { return nil }
        return DeckHello(deviceId: deviceId, nonce: Data(bytes[(5 + length)...]))
    }

    public static func deckHello(deviceId: String, nonce: Data) -> Data {
        var data = magic
        data.append(UInt8(deviceId.utf8.count))
        data.append(contentsOf: deviceId.utf8)
        data.append(nonce)
        return data
    }

    public static func hostHello(nonce: Data) -> Data { magic + nonce }

    public static func parseHostHello(_ data: Data) -> Data? {
        guard data.count == 4 + nonceSize, data.prefix(4) == magic else { return nil }
        return Data(data.suffix(nonceSize))
    }

    public static func randomNonce() -> Data {
        SymmetricKey(size: .bits256).withUnsafeBytes { Data($0) }
    }

    public enum Direction: String, Sendable {
        case deckToHost = "deck-to-host"
        case hostToDeck = "host-to-deck"
    }

    public static func key(linkKey: Data, deckNonce: Data, hostNonce: Data, direction: Direction,
                           deviceId: String) -> SymmetricKey {
        HKDF<SHA256>.deriveKey(
            inputKeyMaterial: SymmetricKey(data: linkKey),
            salt: deckNonce + hostNonce,
            info: Data("deckpult wifi v1 \(direction.rawValue) \(deviceId)".utf8),
            outputByteCount: 32)
    }
}

/// One direction of encrypted packets: AES-256-GCM with a counter nonce, no additional data.
public struct PacketCipher: Sendable {
    private let key: SymmetricKey
    public private(set) var counter: UInt64 = 0

    public init(key: SymmetricKey) {
        self.key = key
    }

    public enum Failure: Error, Sendable, Equatable {
        case tooLarge
        case invalid
    }

    private static func nonce(_ counter: UInt64) -> AES.GCM.Nonce {
        var bytes = [UInt8](repeating: 0, count: 12)
        for i in 0..<8 { bytes[4 + i] = UInt8(truncatingIfNeeded: counter >> (8 * (7 - i))) }
        return try! AES.GCM.Nonce(data: bytes)  // 12 bytes is always a valid GCM nonce
    }

    /// Encrypts the next packet.
    public mutating func seal(_ envelope: Data) throws(Failure) -> Data {
        guard envelope.count <= LinkLimits.maxEnvelopeSize, counter < .max else { throw .tooLarge }
        guard let box = try? AES.GCM.seal(envelope, using: key, nonce: Self.nonce(counter)) else { throw .invalid }
        counter += 1
        return box.ciphertext + box.tag
    }

    /// Decrypts the next packet. Any failure (wrong key, replayed, reordered or truncated packet) throws; the counter
    /// does not move, and the caller must end the connection.
    public mutating func open(_ packet: Data) throws(Failure) -> Data {
        guard packet.count >= LinkLimits.tagSize, packet.count <= LinkLimits.maxWifiPacket, counter < .max else {
            throw .invalid
        }
        let split = packet.count - LinkLimits.tagSize
        guard let box = try? AES.GCM.SealedBox(
                nonce: Self.nonce(counter), ciphertext: packet.prefix(split), tag: packet.suffix(LinkLimits.tagSize)),
              let plain = try? AES.GCM.open(box, using: key)
        else { throw .invalid }
        counter += 1
        return plain
    }
}

/// Both directions of one authenticated Wi-Fi link, seen from one side.
public struct SecureChannel: Sendable {
    public var outgoing: PacketCipher
    public var incoming: PacketCipher

    /// The host's side: sends host-to-deck, receives deck-to-host.
    public static func host(linkKey: Data, deckNonce: Data, hostNonce: Data, deviceId: String) -> SecureChannel {
        SecureChannel(
            outgoing: PacketCipher(key: WifiHandshake.key(
                linkKey: linkKey, deckNonce: deckNonce, hostNonce: hostNonce, direction: .hostToDeck, deviceId: deviceId)),
            incoming: PacketCipher(key: WifiHandshake.key(
                linkKey: linkKey, deckNonce: deckNonce, hostNonce: hostNonce, direction: .deckToHost, deviceId: deviceId)))
    }

    /// The deck's side (used by tests that play a deck).
    public static func deck(linkKey: Data, deckNonce: Data, hostNonce: Data, deviceId: String) -> SecureChannel {
        let host = host(linkKey: linkKey, deckNonce: deckNonce, hostNonce: hostNonce, deviceId: deviceId)
        return SecureChannel(outgoing: host.incoming, incoming: host.outgoing)
    }
}
