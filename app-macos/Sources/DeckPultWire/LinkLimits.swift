/// Size limits from docs/LINK.md.
public enum LinkLimits {
    /// An encoded `Envelope` is at most this long; longer ones are dropped without being buffered.
    public static let maxEnvelopeSize = 33_024
    /// CRC-32 after the envelope in a USB frame.
    public static let crcSize = 4
    /// AES-GCM tag after the envelope in a Wi-Fi packet.
    public static let tagSize = 16
    /// Longest Wi-Fi packet (one WebSocket message).
    public static let maxWifiPacket = maxEnvelopeSize + tagSize
    /// Longest COBS-encoded USB frame body (envelope + CRC, plus one code byte per 254 bytes and one more).
    public static let maxCOBSPiece = (maxEnvelopeSize + crcSize) + (maxEnvelopeSize + crcSize) / 254 + 1
}
