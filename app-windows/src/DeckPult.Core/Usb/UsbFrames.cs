using System.Buffers.Binary;
using DeckPult.Core.Link;

namespace DeckPult.Core.Usb;

/// <summary>IEEE CRC-32 (zlib), as LINK.md requires. Table-driven; no package needed.</summary>
public static class Crc32
{
    private static readonly uint[] Table = BuildTable();

    private static uint[] BuildTable()
    {
        var table = new uint[256];
        for (uint i = 0; i < 256; i++)
        {
            var c = i;
            for (var k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        return table;
    }

    public static uint Compute(ReadOnlySpan<byte> data)
    {
        var crc = 0xFFFFFFFFu;
        foreach (var b in data) crc = Table[(crc ^ b) & 0xFF] ^ (crc >> 8);
        return crc ^ 0xFFFFFFFFu;
    }
}

/// <summary>
/// USB frames (LINK.md, "Frames"): <c>0x00 COBS(envelope | CRC-32 LE) 0x00</c>.
/// </summary>
public static class UsbFrame
{
    /// <summary>Longest COBS body of a valid frame: envelope + CRC plus one code byte per 254 data bytes.</summary>
    public static readonly int MaxEncodedBody = MaxCobsLength(LinkLimits.MaxEnvelopeBytes + 4);

    public static int MaxCobsLength(int dataLength) => dataLength + dataLength / 254 + 1;

    /// <summary>Encodes one frame, both zero bytes included.</summary>
    public static byte[] Encode(ReadOnlySpan<byte> envelope)
    {
        if (envelope.Length > LinkLimits.MaxEnvelopeBytes)
            throw new ArgumentException($"envelope is {envelope.Length} bytes, limit {LinkLimits.MaxEnvelopeBytes}");
        var data = new byte[envelope.Length + 4];
        envelope.CopyTo(data);
        BinaryPrimitives.WriteUInt32LittleEndian(data.AsSpan(envelope.Length), Crc32.Compute(envelope));
        var output = new byte[MaxCobsLength(data.Length) + 2];
        var length = CobsEncode(data, output.AsSpan(1));
        output[0] = 0;
        output[length + 1] = 0;
        return output.AsSpan(0, length + 2).ToArray();
    }

    /// <summary>Standard COBS without the trailing zero. Returns the number of bytes written.</summary>
    public static int CobsEncode(ReadOnlySpan<byte> data, Span<byte> output)
    {
        var codeIndex = 0;
        var write = 1;
        byte code = 1;
        for (var i = 0; i < data.Length; i++)
        {
            if (data[i] == 0)
            {
                output[codeIndex] = code;
                codeIndex = write++;
                code = 1;
                continue;
            }
            output[write++] = data[i];
            code++;
            if (code == 0xFF && i != data.Length - 1)
            {
                output[codeIndex] = code;
                codeIndex = write++;
                code = 1;
            }
        }
        output[codeIndex] = code;
        return write;
    }

    /// <summary>Decodes COBS in place-free form. Returns the decoded length, or -1 if <paramref name="encoded"/> is not valid COBS.</summary>
    public static int CobsDecode(ReadOnlySpan<byte> encoded, Span<byte> output)
    {
        var read = 0;
        var write = 0;
        while (read < encoded.Length)
        {
            var code = encoded[read++];
            if (code == 0) return -1;
            var count = code - 1;
            if (read + count > encoded.Length) return -1;
            for (var k = 0; k < count; k++)
            {
                var b = encoded[read++];
                if (b == 0) return -1;
                output[write++] = b;
            }
            if (code != 0xFF && read < encoded.Length) output[write++] = 0;
        }
        return write;
    }

    /// <summary>
    /// Checks one piece between zero bytes. Returns the envelope bytes if the piece is valid COBS with a matching CRC,
    /// otherwise null (the piece is log text).
    /// </summary>
    public static byte[]? TryDecodePiece(ReadOnlySpan<byte> piece)
    {
        if (piece.Length < 2 || piece.Length > MaxEncodedBody) return null;
        var buffer = new byte[piece.Length];
        var length = CobsDecode(piece, buffer);
        if (length < 4 || length - 4 > LinkLimits.MaxEnvelopeBytes) return null;
        var envelope = buffer.AsSpan(0, length - 4);
        var crc = BinaryPrimitives.ReadUInt32LittleEndian(buffer.AsSpan(length - 4, 4));
        return Crc32.Compute(envelope) == crc ? envelope.ToArray() : null;
    }
}

/// <summary>
/// Splits a serial byte stream at zero bytes into envelopes and log text. Memory stays bounded: a piece longer than
/// the longest valid frame is never buffered whole (LINK.md, rule 5: no allocation for an oversized envelope).
/// Not thread-safe; feed it from one reader.
/// </summary>
public sealed class UsbFrameDecoder
{
    /// <summary>Longest log piece passed on; the rest of a longer piece is dropped.</summary>
    public const int MaxLogPiece = 1024;

    private readonly byte[] _piece = new byte[UsbFrame.MaxEncodedBody];
    private int _length;
    private bool _overflow;

    /// <summary>Called for each valid envelope.</summary>
    public Action<byte[]>? Envelope { get; set; }

    /// <summary>Called for a non-empty piece that is not a frame (text, garbage, oversized frame), at most <see cref="MaxLogPiece"/> bytes.</summary>
    public Action<ReadOnlyMemory<byte>, bool>? Log { get; set; }

    public int OversizedPieces { get; private set; }

    public void Feed(ReadOnlySpan<byte> data)
    {
        foreach (var b in data)
        {
            if (b == 0)
            {
                EndPiece();
                continue;
            }
            if (_length < _piece.Length) _piece[_length++] = b;
            else _overflow = true;
        }
    }

    private void EndPiece()
    {
        if (_overflow)
        {
            OversizedPieces++;
            Log?.Invoke(_piece.AsMemory(0, Math.Min(_length, MaxLogPiece)).ToArray(), true);
        }
        else if (_length > 0)
        {
            var envelope = UsbFrame.TryDecodePiece(_piece.AsSpan(0, _length));
            if (envelope is not null) Envelope?.Invoke(envelope);
            else Log?.Invoke(_piece.AsMemory(0, Math.Min(_length, MaxLogPiece)).ToArray(), _length > MaxLogPiece);
        }
        _length = 0;
        _overflow = false;
    }
}
