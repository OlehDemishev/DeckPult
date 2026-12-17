import Foundation

/// CRC-32 as in zlib (IEEE 802.3, reflected polynomial 0xEDB88320).
public enum CRC32 {
    private static let table: [UInt32] = (0..<256).map { index in
        var crc = UInt32(index)
        for _ in 0..<8 { crc = crc & 1 == 1 ? (crc >> 1) ^ 0xEDB8_8320 : crc >> 1 }
        return crc
    }

    public static func checksum(_ bytes: some Collection<UInt8>) -> UInt32 {
        var crc: UInt32 = 0xFFFF_FFFF
        for byte in bytes { crc = table[Int((crc ^ UInt32(byte)) & 0xFF)] ^ (crc >> 8) }
        return crc ^ 0xFFFF_FFFF
    }
}

/// Consistent Overhead Byte Stuffing, the standard form without a trailing zero.
public enum COBS {
    public static func encode(_ data: some Collection<UInt8>) -> [UInt8] {
        var out: [UInt8] = []
        out.reserveCapacity(data.count + data.count / 254 + 2)
        var block: [UInt8] = []
        block.reserveCapacity(254)
        func flush() {
            out.append(UInt8(block.count + 1))
            out += block
            block.removeAll(keepingCapacity: true)
        }
        var remaining = data.count
        for byte in data {
            remaining -= 1
            if byte == 0 {
                flush()
                continue
            }
            block.append(byte)
            // A full block needs no zero after it; the last block of the data is flushed below.
            if block.count == 254, remaining > 0 { flush() }
        }
        flush()
        return out
    }

    /// Decodes one piece (no zero bytes inside). Returns nil if it is not valid COBS.
    public static func decode(_ piece: some Collection<UInt8>) -> [UInt8]? {
        let bytes = Array(piece)
        var out: [UInt8] = []
        out.reserveCapacity(bytes.count)
        var i = 0
        while i < bytes.count {
            let code = Int(bytes[i])
            guard code != 0, i + code <= bytes.count else { return nil }
            let blockEnd = i + code
            i += 1
            while i < blockEnd {
                guard bytes[i] != 0 else { return nil }
                out.append(bytes[i])
                i += 1
            }
            if code != 0xFF, i < bytes.count { out.append(0) }
        }
        return out
    }
}

/// USB frames (docs/LINK.md, "Frames"): `0x00 COBS(envelope + CRC-32 little-endian) 0x00`.
public enum SerialFrame {
    public static func encode(_ envelope: Data) -> Data {
        var body = [UInt8](envelope)
        let crc = CRC32.checksum(envelope)
        body += [UInt8(crc & 0xFF), UInt8((crc >> 8) & 0xFF), UInt8((crc >> 16) & 0xFF), UInt8(crc >> 24)]
        var frame = Data([0])
        frame.append(contentsOf: COBS.encode(body))
        frame.append(0)
        return frame
    }

    /// The envelope inside one piece between zero bytes, or nil if the piece is not a frame (then it is log text).
    static func envelope(inPiece piece: some Collection<UInt8>) -> Data? {
        guard let body = COBS.decode(piece), body.count >= LinkLimits.crcSize,
              body.count - LinkLimits.crcSize <= LinkLimits.maxEnvelopeSize
        else { return nil }
        let payload = body[..<(body.count - LinkLimits.crcSize)]
        let tail = body[(body.count - LinkLimits.crcSize)...]
        let crc = tail.reversed().reduce(UInt32(0)) { $0 << 8 | UInt32($1) }
        return CRC32.checksum(payload) == crc ? Data(payload) : nil
    }
}

/// Splits the serial byte stream into envelopes and log text, incrementally.
///
/// The buffer never grows beyond the longest possible frame: a longer piece cannot be a frame, so its bytes are
/// passed on as log text as they come and nothing is kept for it.
public struct SerialFrameDecoder: Sendable {
    public enum Output: Sendable, Equatable {
        case envelope(Data)
        case log(Data)
    }

    /// Largest number of bytes ever buffered.
    public static let capacity = LinkLimits.maxCOBSPiece

    private var piece: [UInt8] = []
    /// The current piece already overflowed, so it is log text whatever comes next.
    private var overflowed = false

    public init() {}

    /// Bytes currently buffered (for tests).
    public var buffered: Int { piece.count }

    public mutating func feed(_ bytes: some Sequence<UInt8>) -> [Output] {
        var outputs: [Output] = []
        for byte in bytes {
            if byte == 0 {
                finishPiece(into: &outputs)
                continue
            }
            if piece.count == Self.capacity {
                outputs.append(.log(Data(piece)))
                piece.removeAll(keepingCapacity: true)
                overflowed = true
            }
            piece.append(byte)
        }
        return outputs
    }

    private mutating func finishPiece(into outputs: inout [Output]) {
        defer {
            piece.removeAll(keepingCapacity: piece.capacity <= 4096)
            overflowed = false
        }
        guard !piece.isEmpty else { return }
        if !overflowed, let envelope = SerialFrame.envelope(inPiece: piece) {
            outputs.append(.envelope(envelope))
        } else {
            outputs.append(.log(Data(piece)))
        }
    }
}
