using DeckPult.Core.Link;
using DeckPult.Core.Usb;
using DeckPult.Core.Wifi;
using static DeckPult.Tests.Link.TestData;

namespace DeckPult.Tests.Link;

public class UsbFrameNegativeTests
{
    private static (List<byte[]> Envelopes, List<byte[]> Logs, UsbFrameDecoder Decoder) Decoder()
    {
        var envelopes = new List<byte[]>();
        var logs = new List<byte[]>();
        var decoder = new UsbFrameDecoder { Envelope = envelopes.Add, Log = (p, _) => logs.Add(p.ToArray()) };
        return (envelopes, logs, decoder);
    }

    [Fact]
    public void GarbageIsLogNotEnvelope()
    {
        var (envelopes, logs, decoder) = Decoder();
        var random = new Random(42);
        var garbage = new byte[5000];
        random.NextBytes(garbage);
        decoder.Feed(garbage);
        decoder.Feed([0]);
        Assert.Empty(envelopes);
        Assert.NotEmpty(logs);
    }

    [Fact]
    public void BadCrcIsLog()
    {
        var frame = UsbFrame.Encode([0x08, 0x01, 0x62, 0x00]);
        frame[^2] ^= 0x01;
        if (frame[^2] == 0) frame[^2] = 0x03;
        var (envelopes, logs, decoder) = Decoder();
        decoder.Feed(frame);
        Assert.Empty(envelopes);
        Assert.Single(logs);
    }

    [Fact]
    public void TruncatedFrameIsLogAndNextFrameStillDecodes()
    {
        var good = UsbFrame.Encode([0x08, 0x02, 0x10, 0x01]);
        var (envelopes, logs, decoder) = Decoder();
        decoder.Feed(good.AsSpan(0, good.Length - 3)); // cut inside the frame…
        decoder.Feed(good);                             // …the next frame's leading zero ends the piece
        Assert.Single(envelopes);
        Assert.Single(logs);
    }

    [Fact]
    public void LargestEnvelopeRoundTrips()
    {
        var payload = new byte[LinkLimits.MaxEnvelopeBytes];
        new Random(1).NextBytes(payload);
        var (envelopes, _, decoder) = Decoder();
        decoder.Feed(UsbFrame.Encode(payload));
        Assert.Equal(payload, Assert.Single(envelopes));
    }

    [Fact]
    public void OversizedFrameIsDroppedWithoutBufferingIt()
    {
        Assert.Throws<ArgumentException>(() => UsbFrame.Encode(new byte[LinkLimits.MaxEnvelopeBytes + 1]));
        // Build what a broken sender would emit: a valid-looking COBS body for one byte too many.
        var payload = Enumerable.Repeat((byte)0x55, LinkLimits.MaxEnvelopeBytes + 5).ToArray();
        var body = new byte[UsbFrame.MaxCobsLength(payload.Length)];
        var length = UsbFrame.CobsEncode(payload, body);
        var (envelopes, logs, decoder) = Decoder();
        decoder.Feed([0]);
        decoder.Feed(body.AsSpan(0, length));
        // A megabyte of non-zero bytes afterwards must not grow anything.
        var flood = Enumerable.Repeat((byte)0x41, 1_000_000).ToArray();
        decoder.Feed(flood);
        decoder.Feed([0]);
        Assert.Empty(envelopes);
        Assert.Equal(1, decoder.OversizedPieces);
        Assert.True(logs.Single().Length <= UsbFrameDecoder.MaxLogPiece);
        decoder.Feed(UsbFrame.Encode([0x08, 0x01]));
        Assert.Single(envelopes);
    }

    [Fact]
    public void InvalidCobsIsRejected()
    {
        Assert.Null(UsbFrame.TryDecodePiece([0x05, 0x01]));          // block claims 4 bytes, has 1
        Assert.Null(UsbFrame.TryDecodePiece([0x01]));                // decodes to one zero, no room for CRC
        Assert.Equal(-1, UsbFrame.CobsDecode([0x03, 0x00, 0x01], new byte[8]));
    }
}

public class WifiCryptoNegativeTests
{
    private static readonly byte[] LinkKey = Enumerable.Range(0, 32).Select(i => (byte)i).ToArray();
    private static readonly byte[] NonceD = Enumerable.Repeat((byte)0xd0, 32).ToArray();
    private static readonly byte[] NonceH = Enumerable.Repeat((byte)0x40, 32).ToArray();
    private const string Id = "dp-a1b2c3d4e5f6";

    private static PacketCipher Cipher(byte[]? linkKey = null, string direction = WifiHandshake.DeckToHost, string id = Id) =>
        new(WifiHandshake.DeriveKey(linkKey ?? LinkKey, NonceD, NonceH, direction, id));

    [Fact]
    public void WrongKeyFails()
    {
        var other = LinkKey.ToArray();
        other[0] ^= 1;
        using var deck = Cipher(other);
        using var host = Cipher();
        Assert.Null(host.Open(deck.Seal([1, 2, 3])));
    }

    [Fact]
    public void WrongDirectionOrDeviceFails()
    {
        using var deck = Cipher();
        Assert.Null(Cipher(direction: WifiHandshake.HostToDeck).Open(deck.Seal([1])));
        using var deck2 = Cipher();
        Assert.Null(Cipher(id: "dp-000000000000").Open(deck2.Seal([1])));
    }

    [Fact]
    public void ReplayFails()
    {
        using var deck = Cipher();
        using var host = Cipher();
        var p0 = deck.Seal([1]);
        Assert.NotNull(host.Open(p0));
        Assert.Null(host.Open(p0));
    }

    [Fact]
    public void ReorderFails()
    {
        using var deck = Cipher();
        using var host = Cipher();
        var p0 = deck.Seal([1]);
        var p1 = deck.Seal([2]);
        Assert.Null(host.Open(p1));
        _ = p0;
    }

    [Fact]
    public void TruncationAndTamperingFail()
    {
        using var deck = Cipher();
        var packet = deck.Seal([1, 2, 3, 4]);
        Assert.Null(Cipher().Open(packet.AsSpan(0, packet.Length - 1)));
        Assert.Null(Cipher().Open(packet.AsSpan(0, 15)));
        Assert.Null(Cipher().Open([]));
        var tampered = packet.ToArray();
        tampered[0] ^= 0x80;
        Assert.Null(Cipher().Open(tampered));
    }

    [Fact]
    public void OversizedIsRefused()
    {
        using var deck = Cipher();
        Assert.Throws<ArgumentException>(() => deck.Seal(new byte[LinkLimits.MaxEnvelopeBytes + 1]));
        Assert.Null(Cipher().Open(new byte[PacketCipher.MaxPacketLength + 1]));
    }

    [Theory]
    [InlineData("")]
    [InlineData("44505731")]                       // magic only
    [InlineData("4450573100")]                     // zero-length id
    [InlineData("58505731016400")]                 // wrong magic
    public void MalformedDeckHelloIsRefused(string hex) =>
        Assert.False(WifiHandshake.TryParseDeckHello(Hex(hex), out _, out _));

    [Fact]
    public void DeckHelloWithWrongLengthIsRefused()
    {
        var hello = WifiHandshake.EncodeDeckHello(Id, NonceD);
        Assert.False(WifiHandshake.TryParseDeckHello(hello.AsSpan(0, hello.Length - 1), out _, out _));
        Assert.False(WifiHandshake.TryParseDeckHello([.. hello, 0], out _, out _));
    }
}
