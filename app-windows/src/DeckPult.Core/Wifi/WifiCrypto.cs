using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;
using DeckPult.Core.Link;

namespace DeckPult.Core.Wifi;

/// <summary>The two plain handshake messages and the key derivation of LINK.md ("Handshake and encryption").</summary>
public static class WifiHandshake
{
    public const int NonceLength = 32;
    public const int KeyLength = 32;
    public const int MaxDeviceIdLength = 255;
    private static ReadOnlySpan<byte> Magic => "DPW1"u8;

    /// <summary>Longest valid deck hello: magic, length byte, device id, nonce.</summary>
    public const int MaxDeckHelloLength = 4 + 1 + MaxDeviceIdLength + NonceLength;

    public static byte[] EncodeDeckHello(string deviceId, ReadOnlySpan<byte> nonceDeck)
    {
        var id = Encoding.UTF8.GetBytes(deviceId);
        if (id.Length is 0 or > MaxDeviceIdLength) throw new ArgumentException("device id length");
        if (nonceDeck.Length != NonceLength) throw new ArgumentException("nonce length");
        var result = new byte[4 + 1 + id.Length + NonceLength];
        Magic.CopyTo(result);
        result[4] = (byte)id.Length;
        id.CopyTo(result, 5);
        nonceDeck.CopyTo(result.AsSpan(5 + id.Length));
        return result;
    }

    /// <summary>Parses the deck's first message; false if it is malformed in any way.</summary>
    public static bool TryParseDeckHello(ReadOnlySpan<byte> message, out string deviceId, out byte[] nonceDeck)
    {
        deviceId = "";
        nonceDeck = [];
        if (message.Length < 4 + 1 + 1 + NonceLength || !message[..4].SequenceEqual(Magic)) return false;
        int idLength = message[4];
        if (idLength == 0 || message.Length != 4 + 1 + idLength + NonceLength) return false;
        try
        {
            deviceId = new UTF8Encoding(false, true).GetString(message.Slice(5, idLength));
        }
        catch (DecoderFallbackException)
        {
            return false;
        }
        nonceDeck = message[(5 + idLength)..].ToArray();
        return true;
    }

    public static byte[] EncodeHostHello(ReadOnlySpan<byte> nonceHost)
    {
        if (nonceHost.Length != NonceLength) throw new ArgumentException("nonce length");
        var result = new byte[4 + NonceLength];
        Magic.CopyTo(result);
        nonceHost.CopyTo(result.AsSpan(4));
        return result;
    }

    public static bool TryParseHostHello(ReadOnlySpan<byte> message, out byte[] nonceHost)
    {
        nonceHost = [];
        if (message.Length != 4 + NonceLength || !message[..4].SequenceEqual(Magic)) return false;
        nonceHost = message[4..].ToArray();
        return true;
    }

    public const string DeckToHost = "deck-to-host";
    public const string HostToDeck = "host-to-deck";

    /// <summary>HKDF-SHA256(ikm = link key, salt = nonce_d | nonce_h, info = "deckpult wifi v1 {direction} {deviceId}").</summary>
    public static byte[] DeriveKey(ReadOnlySpan<byte> linkKey, ReadOnlySpan<byte> nonceDeck, ReadOnlySpan<byte> nonceHost,
        string direction, string deviceId)
    {
        if (linkKey.Length != KeyLength) throw new ArgumentException("link key length");
        Span<byte> salt = stackalloc byte[NonceLength * 2];
        nonceDeck.CopyTo(salt);
        nonceHost.CopyTo(salt[NonceLength..]);
        var info = Encoding.UTF8.GetBytes($"deckpult wifi v1 {direction} {deviceId}");
        var key = new byte[KeyLength];
        HKDF.DeriveKey(HashAlgorithmName.SHA256, linkKey, key, salt, info);
        return key;
    }
}

/// <summary>
/// One direction of the encrypted Wi-Fi channel: AES-256-GCM, nonce = 4 zero bytes | counter (8 bytes BE), counter
/// 0, 1, 2, … A receiver accepts only the next counter, so a replayed, reordered or dropped packet fails to decrypt.
/// Not thread-safe; one sender or one receiver.
/// </summary>
public sealed class PacketCipher : IDisposable
{
    public const int TagLength = 16;
    public const int MaxPacketLength = LinkLimits.MaxEnvelopeBytes + TagLength;

    private readonly AesGcm _aes;
    private ulong _counter;
    private bool _exhausted;

    public PacketCipher(byte[] key)
    {
        _aes = new AesGcm(key, TagLength);
        CryptographicOperations.ZeroMemory(key);
    }

    public ulong Counter => _counter;

    public byte[] Seal(ReadOnlySpan<byte> envelope)
    {
        if (envelope.Length > LinkLimits.MaxEnvelopeBytes) throw new ArgumentException("envelope too long");
        var nonce = NextNonce();
        var packet = new byte[envelope.Length + TagLength];
        _aes.Encrypt(nonce, envelope, packet.AsSpan(0, envelope.Length), packet.AsSpan(envelope.Length));
        return packet;
    }

    /// <summary>Returns the envelope, or null if the packet is not the next valid one (the caller ends the link).</summary>
    public byte[]? Open(ReadOnlySpan<byte> packet)
    {
        if (packet.Length < TagLength || packet.Length > MaxPacketLength || _exhausted) return null;
        Span<byte> nonce = stackalloc byte[12];
        nonce.Clear();
        BinaryPrimitives.WriteUInt64BigEndian(nonce[4..], _counter);
        var plain = new byte[packet.Length - TagLength];
        try
        {
            _aes.Decrypt(nonce, packet[..^TagLength], packet[^TagLength..], plain);
        }
        catch (CryptographicException)
        {
            return null;
        }
        Advance();
        return plain;
    }

    private byte[] NextNonce()
    {
        if (_exhausted) throw new InvalidOperationException("packet counter exhausted");
        var nonce = new byte[12];
        BinaryPrimitives.WriteUInt64BigEndian(nonce.AsSpan(4), _counter);
        Advance();
        return nonce;
    }

    private void Advance()
    {
        if (_counter == ulong.MaxValue) _exhausted = true;
        else _counter++;
    }

    public void Dispose() => _aes.Dispose();
}
