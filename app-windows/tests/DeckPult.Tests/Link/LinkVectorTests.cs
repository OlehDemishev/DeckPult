using System.Text.Json;
using DeckPult.Core.Usb;
using DeckPult.Core.Wifi;
using static DeckPult.Tests.Link.TestData;

namespace DeckPult.Tests.Link;

/// <summary>Every golden example of tests/link-vectors.json (docs/LINK.md).</summary>
public class LinkVectorTests
{
    private static readonly JsonElement Vectors =
        JsonDocument.Parse(File.ReadAllText(FindRepoFile(Path.Combine("tests", "link-vectors.json")))).RootElement;

    private static JsonElement Usb => Vectors.GetProperty("usb");
    private static JsonElement Wifi => Vectors.GetProperty("wifi");
    private static byte[] W(string name) => Hex(Wifi.GetProperty(name).GetString()!);

    public static TheoryData<string> FrameNames()
    {
        var data = new TheoryData<string>();
        foreach (var f in Usb.GetProperty("frames").EnumerateArray()) data.Add(f.GetProperty("name").GetString()!);
        return data;
    }

    private static (byte[] Payload, byte[] Frame) Frame(string name)
    {
        var f = Usb.GetProperty("frames").EnumerateArray().Single(x => x.GetProperty("name").GetString() == name);
        return (Hex(f.GetProperty("payload").GetString()!), Hex(f.GetProperty("frame").GetString()!));
    }

    [Theory]
    [MemberData(nameof(FrameNames))]
    public void EncodesUsbFrame(string name)
    {
        var (payload, frame) = Frame(name);
        Assert.Equal(Convert.ToHexString(frame), Convert.ToHexString(UsbFrame.Encode(payload)));
    }

    [Theory]
    [MemberData(nameof(FrameNames))]
    public void DecodesUsbFrame(string name)
    {
        var (payload, frame) = Frame(name);
        var decoder = new UsbFrameDecoder();
        var got = new List<byte[]>();
        decoder.Envelope = got.Add;
        decoder.Feed(frame);
        Assert.Equal(payload, Assert.Single(got));
    }

    [Theory]
    [InlineData(1)]
    [InlineData(3)]
    [InlineData(4096)]
    public void SplitsUsbStream(int chunk)
    {
        var bytes = Hex(Usb.GetProperty("stream").GetProperty("bytes").GetString()!);
        var expected = Usb.GetProperty("stream").GetProperty("envelopes").EnumerateArray().Select(e => e.GetString()!).ToList();
        var decoder = new UsbFrameDecoder();
        var got = new List<string>();
        var logs = new List<string>();
        decoder.Envelope = e => got.Add(Convert.ToHexString(e).ToLowerInvariant());
        decoder.Log = (piece, _) => logs.Add(System.Text.Encoding.UTF8.GetString(piece.Span));
        for (var i = 0; i < bytes.Length; i += chunk) decoder.Feed(bytes.AsSpan(i, Math.Min(chunk, bytes.Length - i)));
        Assert.Equal(expected, got);
        Assert.Contains("boot log line\n", logs);
        Assert.Contains("log between frames\n", logs);
    }

    [Fact]
    public void EncodesAndParsesHandshake()
    {
        var deviceId = Wifi.GetProperty("deviceId").GetString()!;
        Assert.Equal(W("deckHello"), WifiHandshake.EncodeDeckHello(deviceId, W("nonceDeck")));
        Assert.Equal(W("hostHello"), WifiHandshake.EncodeHostHello(W("nonceHost")));

        Assert.True(WifiHandshake.TryParseDeckHello(W("deckHello"), out var id, out var nonceDeck));
        Assert.Equal(deviceId, id);
        Assert.Equal(W("nonceDeck"), nonceDeck);
        Assert.True(WifiHandshake.TryParseHostHello(W("hostHello"), out var nonceHost));
        Assert.Equal(W("nonceHost"), nonceHost);
    }

    [Fact]
    public void DerivesDirectionKeys()
    {
        var deviceId = Wifi.GetProperty("deviceId").GetString()!;
        Assert.Equal(W("keyDeckToHost"),
            WifiHandshake.DeriveKey(W("linkKey"), W("nonceDeck"), W("nonceHost"), WifiHandshake.DeckToHost, deviceId));
        Assert.Equal(W("keyHostToDeck"),
            WifiHandshake.DeriveKey(W("linkKey"), W("nonceDeck"), W("nonceHost"), WifiHandshake.HostToDeck, deviceId));
    }

    [Theory]
    [InlineData("deckToHost", "keyDeckToHost")]
    [InlineData("hostToDeck", "keyHostToDeck")]
    public void SealsAndOpensPackets(string direction, string keyName)
    {
        using var seal = new PacketCipher(W(keyName));
        using var open = new PacketCipher(W(keyName));
        foreach (var packet in Wifi.GetProperty(direction).EnumerateArray())
        {
            Assert.Equal((ulong)packet.GetProperty("counter").GetInt32(), seal.Counter);
            var envelope = Hex(packet.GetProperty("envelope").GetString()!);
            var sealedPacket = Hex(packet.GetProperty("packet").GetString()!);
            Assert.Equal(Convert.ToHexString(sealedPacket), Convert.ToHexString(seal.Seal(envelope)));
            Assert.Equal(envelope, open.Open(sealedPacket));
        }
    }
}
