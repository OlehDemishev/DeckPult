using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Net.WebSockets;
using System.Security.Cryptography;
using System.Text;
using System.Threading.Channels;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;
using DeckPult.Protocol;
using Google.Protobuf;
using static DeckPult.Tests.Link.TestData;

namespace DeckPult.Tests.Link;

/// <summary>A deck on the Wi-Fi side of LINK.md, written against the specification for the tests.</summary>
internal sealed class WifiTestDeck : IAsyncDisposable
{
    private readonly ClientWebSocket _socket = new();
    private PacketCipher? _send;
    private PacketCipher? _receive;
    private uint _seq;

    public byte[]? LastPacket { get; private set; }
    public byte[]? HostNonce { get; private set; }

    public static async Task<WifiTestDeck> ConnectAsync(int port, string path = "/deck", string? origin = null)
    {
        var deck = new WifiTestDeck();
        if (origin is not null) deck._socket.Options.SetRequestHeader("Origin", origin);
        using var cts = new CancellationTokenSource(5000);
        await deck._socket.ConnectAsync(new Uri($"ws://127.0.0.1:{port}{path}"), cts.Token);
        return deck;
    }

    public async Task<bool> HandshakeAsync(string deviceId, byte[] linkKey)
    {
        var nonceDeck = RandomNumberGenerator.GetBytes(32);
        await SendRawAsync(WifiHandshake.EncodeDeckHello(deviceId, nonceDeck));
        var answer = await ReceiveRawAsync();
        if (answer is null || !WifiHandshake.TryParseHostHello(answer, out var nonceHost)) return false;
        HostNonce = nonceHost;
        _send = new PacketCipher(WifiHandshake.DeriveKey(linkKey, nonceDeck, nonceHost, WifiHandshake.DeckToHost, deviceId));
        _receive = new PacketCipher(WifiHandshake.DeriveKey(linkKey, nonceDeck, nonceHost, WifiHandshake.HostToDeck, deviceId));
        return true;
    }

    public Task SendAsync(Envelope envelope)
    {
        envelope.Seq = ++_seq;
        LastPacket = _send!.Seal(envelope.ToByteArray());
        return SendRawAsync(LastPacket);
    }

    public async Task SendRawAsync(byte[] bytes, WebSocketMessageType type = WebSocketMessageType.Binary)
    {
        using var cts = new CancellationTokenSource(5000);
        await _socket.SendAsync(bytes, type, true, cts.Token);
    }

    /// <summary>Next envelope from the host, or null when the host closed the connection.</summary>
    public async Task<Envelope?> ReceiveAsync()
    {
        var packet = await ReceiveRawAsync();
        if (packet is null) return null;
        var plain = _receive!.Open(packet) ?? throw new InvalidDataException("host packet does not decrypt");
        return Envelope.Parser.ParseFrom(plain);
    }

    /// <summary>Next envelope of the given kind (skipping Pings and the like).</summary>
    public async Task<Envelope?> ReceiveAsync(Envelope.BodyOneofCase kind)
    {
        while (true)
        {
            var envelope = await ReceiveAsync();
            if (envelope is null || envelope.BodyCase == kind) return envelope;
        }
    }

    public async Task<byte[]?> ReceiveRawAsync()
    {
        var buffer = new byte[64 * 1024];
        var length = 0;
        using var cts = new CancellationTokenSource(5000);
        try
        {
            while (true)
            {
                var result = await _socket.ReceiveAsync(new ArraySegment<byte>(buffer, length, buffer.Length - length), cts.Token);
                if (result.MessageType == WebSocketMessageType.Close) return null;
                length += result.Count;
                if (result.EndOfMessage) return buffer[..length];
            }
        }
        catch (WebSocketException)
        {
            return null;
        }
    }

    /// <summary>True once the host has ended the connection (within 5 s).</summary>
    public async Task<bool> IsClosedByHostAsync()
    {
        while (true)
        {
            var raw = await ReceiveRawAsync();
            if (raw is null) return true;
        }
    }

    public ValueTask DisposeAsync()
    {
        _socket.Abort();
        _socket.Dispose();
        _send?.Dispose();
        _receive?.Dispose();
        return ValueTask.CompletedTask;
    }
}

public sealed class WifiServerTests : IAsyncLifetime
{
    private const string DeviceId = "dp-a1b2c3d4e5f6";
    private readonly byte[] _linkKey = RandomNumberGenerator.GetBytes(32);
    private readonly MemoryLinkKeyStore _keys = new();
    private readonly DeckRegistry _registry = new(NullLinkLog.Instance);
    private readonly Channel<DeckMessage> _messages = Channel.CreateUnbounded<DeckMessage>();
    private WifiHost _wifi = null!;

    private static WifiServerOptions Options(TimeSpan? authTimeout = null) => new()
    {
        BindAddress = IPAddress.Loopback,
        Ports = [0],
        AuthTimeout = authTimeout ?? TimeSpan.FromSeconds(5),
    };

    public Task InitializeAsync()
    {
        _keys.Set(DeviceId, _linkKey);
        _registry.MessageReceived += m => _messages.Writer.TryWrite(m);
        _wifi = new WifiHost(_keys, _registry, Host, new NoServiceAdvertiser(), () => IPAddress.Loopback, Options(),
            TimeProvider.System, NullLinkLog.Instance);
        _wifi.Start();
        return Task.CompletedTask;
    }

    public async Task DisposeAsync() => await _wifi.DisposeAsync();

    private async Task<int> Port()
    {
        await Eventually(() => _wifi.Port is not null);
        return _wifi.Port!.Value;
    }

    private async Task<WifiTestDeck> AuthenticatedDeck()
    {
        var deck = await WifiTestDeck.ConnectAsync(await Port());
        Assert.True(await deck.HandshakeAsync(DeviceId, _linkKey));
        await deck.SendAsync(Hello(DeviceId, transport: Transport.Wifi));
        var ack = await deck.ReceiveAsync(Envelope.BodyOneofCase.HelloAck);
        Assert.NotNull(ack);
        Assert.Equal(1u, ack.Seq);
        Assert.Equal(Host.HostId, ack.HelloAck.HostId);
        return deck;
    }

    [Fact]
    public async Task FullSessionOverRealWebSocket()
    {
        await using var deck = await AuthenticatedDeck();
        await Eventually(() => _registry.Find(DeviceId)?.ActiveLink == LinkKind.Wifi);

        await deck.SendAsync(KeyEvent(0));
        using var cts = new CancellationTokenSource(5000);
        var message = await _messages.Reader.ReadAsync(cts.Token);
        Assert.Equal((LinkKind.Wifi, "k3"), (message.Link, message.Envelope.KeyEvent.KeyId));

        Assert.Equal(SendResult.Sent, await _registry.SendAsync(DeviceId, new Envelope { ActivePage = new ActivePage { PageId = "p1" } }));
        Assert.Equal("p1", (await deck.ReceiveAsync(Envelope.BodyOneofCase.ActivePage))!.ActivePage.PageId);

        // A WifiConfig must never go out over Wi-Fi.
        Assert.Equal(SendResult.Closed,
            await _registry.SendAsync(DeviceId, new Envelope { WifiConfig = new WifiConfig() }, [LinkKind.Usb, LinkKind.Bluetooth]));
    }

    [Fact]
    public async Task WrongKeyIsDroppedAtTheFirstPacket()
    {
        await using var deck = await WifiTestDeck.ConnectAsync(await Port());
        Assert.True(await deck.HandshakeAsync(DeviceId, RandomNumberGenerator.GetBytes(32)));
        await deck.SendAsync(Hello(DeviceId));
        Assert.True(await deck.IsClosedByHostAsync());
        Assert.Empty(_registry.Decks);
    }

    [Fact]
    public async Task UnknownDeviceGetsANormalAnswerAndIsDroppedAtItsFirstPacket()
    {
        await using var deck = await WifiTestDeck.ConnectAsync(await Port());
        var someKey = RandomNumberGenerator.GetBytes(32);
        Assert.True(await deck.HandshakeAsync("dp-000000000000", someKey));
        Assert.Equal(32, deck.HostNonce!.Length);
        await deck.SendAsync(Hello("dp-000000000000"));
        Assert.True(await deck.IsClosedByHostAsync());
        Assert.Empty(_registry.Decks);
    }

    [Fact]
    public async Task FirstPacketMustBeHelloOfTheSameDevice()
    {
        await using var deck = await WifiTestDeck.ConnectAsync(await Port());
        Assert.True(await deck.HandshakeAsync(DeviceId, _linkKey));
        await deck.SendAsync(Hello("dp-ffffffffffff"));
        Assert.True(await deck.IsClosedByHostAsync());

        await using var deck2 = await WifiTestDeck.ConnectAsync(await Port());
        Assert.True(await deck2.HandshakeAsync(DeviceId, _linkKey));
        await deck2.SendAsync(KeyEvent(1));
        Assert.True(await deck2.IsClosedByHostAsync());
    }

    [Fact]
    public async Task ReplayedPacketEndsTheConnection()
    {
        await using var deck = await AuthenticatedDeck();
        await deck.SendAsync(KeyEvent(0));
        await deck.SendRawAsync(deck.LastPacket!);
        Assert.True(await deck.IsClosedByHostAsync());
        await Eventually(() => _registry.Decks.Count == 0);
    }

    [Fact]
    public async Task OversizedOrTextMessageEndsTheConnection()
    {
        await using var deck = await AuthenticatedDeck();
        await deck.SendRawAsync(new byte[PacketCipher.MaxPacketLength + 1]);
        Assert.True(await deck.IsClosedByHostAsync());

        await using var deck2 = await AuthenticatedDeck();
        await deck2.SendRawAsync("hello"u8.ToArray(), WebSocketMessageType.Text);
        Assert.True(await deck2.IsClosedByHostAsync());
    }

    [Fact]
    public async Task MalformedHandshakeIsDropped()
    {
        await using var deck = await WifiTestDeck.ConnectAsync(await Port());
        await deck.SendRawAsync(Encoding.ASCII.GetBytes("DPW0garbage"));
        Assert.True(await deck.IsClosedByHostAsync());
    }

    [Fact]
    public async Task NewerLinkReplacesTheOlderOne()
    {
        await using var first = await AuthenticatedDeck();
        await using var second = await AuthenticatedDeck();
        Assert.True(await first.IsClosedByHostAsync());
        Assert.Single(_registry.Decks);
    }

    [Fact]
    public async Task OriginHeaderIsRefused()
    {
        var port = await Port();
        await Assert.ThrowsAnyAsync<WebSocketException>(() => WifiTestDeck.ConnectAsync(port, origin: "http://example.com"));
        Assert.Equal(403, await RawStatus(port, "GET /deck HTTP/1.1\r\nHost: x\r\nOrigin: null\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
            + "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n"));
    }

    [Fact]
    public async Task OtherPathsAreRefused()
    {
        var port = await Port();
        await Assert.ThrowsAnyAsync<WebSocketException>(() => WifiTestDeck.ConnectAsync(port, path: "/"));
        await Assert.ThrowsAnyAsync<WebSocketException>(() => WifiTestDeck.ConnectAsync(port, path: "/deck/"));
        Assert.Equal(404, await RawStatus(port, "GET /deck?x=1 HTTP/1.1\r\nHost: x\r\n\r\n"));
        Assert.Equal(400, await RawStatus(port, "GET /deck HTTP/1.1\r\nHost: x\r\n\r\n"));
    }

    private static async Task<int> RawStatus(int port, string request)
    {
        using var client = new TcpClient();
        await client.ConnectAsync(IPAddress.Loopback, port);
        var stream = client.GetStream();
        await stream.WriteAsync(Encoding.ASCII.GetBytes(request));
        using var reader = new StreamReader(stream, Encoding.ASCII);
        var status = await reader.ReadLineAsync().WaitAsync(TimeSpan.FromSeconds(5));
        return int.Parse(status!.Split(' ')[1]);
    }

    /// <summary>True if the server closed (or reset) the connection within the time; never disturbs the socket.</summary>
    private static async Task<bool> ClosedByServer(TcpClient client, int timeoutMs)
    {
        var deadline = DateTime.UtcNow.AddMilliseconds(timeoutMs);
        while (DateTime.UtcNow < deadline)
        {
            try
            {
                if (client.Client.Poll(10_000, SelectMode.SelectRead) && client.Client.Available == 0) return true;
            }
            catch (SocketException)
            {
                return true;
            }
            await Task.Yield();
        }
        return false;
    }

    [Fact]
    public async Task IdleConnectionIsDroppedAfterTheAuthTimeout()
    {
        var server = new WifiLinkServer(_keys, Options(TimeSpan.FromMilliseconds(300)), TimeProvider.System, NullLinkLog.Instance, _ => { });
        server.Start();
        await using var _ = server;
        using var client = new TcpClient();
        await client.ConnectAsync(IPAddress.Loopback, server.Port);
        Assert.True(await ClosedByServer(client, 3000));
        await Eventually(() => server.UnauthenticatedCount == 0);
    }

    [Fact]
    public async Task IdleConnectionIsDroppedOnTheFakeClock()
    {
        var time = new FakeTimeProvider();
        var server = new WifiLinkServer(_keys, Options(), time, NullLinkLog.Instance, _ => { });
        server.Start();
        await using var _ = server;
        using var client = new TcpClient();
        await client.ConnectAsync(IPAddress.Loopback, server.Port);
        await Eventually(() => server.UnauthenticatedCount == 1);
        await Task.Delay(50);
        time.Advance(TimeSpan.FromSeconds(4.9));
        Assert.False(await ClosedByServer(client, 200));
        // On a busy machine the server may arm its timer only after the first Advance: give it more fake time then.
        var closed = false;
        for (var i = 0; i < 20 && !closed; i++)
        {
            time.Advance(TimeSpan.FromSeconds(i == 0 ? 0.1 : 5));
            closed = await ClosedByServer(client, 200);
        }
        Assert.True(closed);
    }

    [Fact]
    public async Task AtMostEightUnauthenticatedConnections()
    {
        var server = new WifiLinkServer(_keys, Options(), TimeProvider.System, NullLinkLog.Instance, _ => { });
        server.Start();
        await using var _ = server;
        var clients = new List<TcpClient>();
        try
        {
            for (var i = 0; i < 8; i++)
            {
                var c = new TcpClient();
                await c.ConnectAsync(IPAddress.Loopback, server.Port);
                clients.Add(c);
            }
            await Eventually(() => server.UnauthenticatedCount == 8);
            using var ninth = new TcpClient();
            try
            {
                await ninth.ConnectAsync(IPAddress.Loopback, server.Port);
                Assert.True(await ClosedByServer(ninth, 3000));
            }
            catch (SocketException ex) when (ex.SocketErrorCode == SocketError.ConnectionReset)
            {
                // Refused so fast that connecting itself reports the reset.
            }
            foreach (var c in clients) Assert.False(await ClosedByServer(c, 50));

            clients[0].Dispose();
            await Eventually(() => server.UnauthenticatedCount == 7);
        }
        finally
        {
            foreach (var c in clients) c.Dispose();
        }
    }

    [Fact]
    public async Task FallsBackToAnotherPortWhenTheFirstIsTaken()
    {
        var blocker = new TcpListener(IPAddress.Loopback, 0);
        blocker.Start();
        try
        {
            var taken = ((IPEndPoint)blocker.LocalEndpoint).Port;
            var server = new WifiLinkServer(_keys, new WifiServerOptions { BindAddress = IPAddress.Loopback, Ports = [taken, 0] },
                TimeProvider.System, NullLinkLog.Instance, _ => { });
            server.Start();
            await using var _ = server;
            Assert.NotEqual(taken, server.Port);
            Assert.True(server.Port > 0);
        }
        finally
        {
            blocker.Stop();
        }
    }
}

public class WifiHostTests
{
    [Fact]
    public async Task ListensOnlyWhileADeckHasAKey()
    {
        var keys = new MemoryLinkKeyStore();
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var advertiser = new RecordingAdvertiser();
        await using var wifi = new WifiHost(keys, registry, Host, advertiser, () => IPAddress.Loopback,
            new WifiServerOptions { BindAddress = IPAddress.Loopback, Ports = [0] }, TimeProvider.System, NullLinkLog.Instance);
        wifi.Start();
        await Task.Delay(50);
        Assert.Null(wifi.Port);
        Assert.Empty(advertiser.Calls);

        var key = RandomNumberGenerator.GetBytes(32);
        keys.Set("dp-a1b2c3d4e5f6", key);
        await Eventually(() => wifi.Port is not null);
        Assert.Equal($"advertise {Host.HostId} {wifi.Port} 127.0.0.1", advertiser.Calls.Single());

        await using (var deck = await WifiTestDeck.ConnectAsync(wifi.Port!.Value))
        {
            Assert.True(await deck.HandshakeAsync("dp-a1b2c3d4e5f6", key));
            await deck.SendAsync(Hello(transport: Transport.Wifi));
            Assert.NotNull(await deck.ReceiveAsync(Envelope.BodyOneofCase.HelloAck));
            await Eventually(() => registry.Decks.Count == 1);

            // Key deleted: link closed, listener and advertisement gone.
            keys.Delete("dp-a1b2c3d4e5f6");
            Assert.True(await deck.IsClosedByHostAsync());
        }
        await Eventually(() => wifi.Port is null && registry.Decks.Count == 0);
        Assert.Equal("withdraw", advertiser.Calls.Last());
    }

    [Fact]
    public async Task ListenerThatCouldNotStartIsRetriedEveryFifteenSeconds()
    {
        var blocker = new TcpListener(IPAddress.Loopback, 0);
        blocker.Start();
        var port = ((IPEndPoint)blocker.LocalEndpoint).Port;
        var time = new FakeTimeProvider();
        var keys = new MemoryLinkKeyStore();
        keys.Set("dp-a1b2c3d4e5f6", RandomNumberGenerator.GetBytes(32));
        await using var wifi = new WifiHost(keys, new DeckRegistry(NullLinkLog.Instance), Host, new NoServiceAdvertiser(),
            () => IPAddress.Loopback, new WifiServerOptions { BindAddress = IPAddress.Loopback, Ports = [port] }, time, NullLinkLog.Instance);
        wifi.Start();
        await wifi.UpdateAsync();
        Assert.Null(wifi.Port); // port taken, as when the network is not up yet at login

        blocker.Stop();
        time.Advance(TimeSpan.FromSeconds(14));
        await Task.Delay(50);
        Assert.Null(wifi.Port);
        time.Advance(TimeSpan.FromSeconds(1));
        await Eventually(() => wifi.Port == port);
    }

    [Fact]
    public async Task ListenerThatDiesComesBackAndLinksSurvive()
    {
        var time = new FakeTimeProvider();
        var keys = new MemoryLinkKeyStore();
        var key = RandomNumberGenerator.GetBytes(32);
        keys.Set("dp-a1b2c3d4e5f6", key);
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var wifi = new WifiHost(keys, registry, Host, new NoServiceAdvertiser(), () => IPAddress.Loopback,
            new WifiServerOptions { BindAddress = IPAddress.Loopback, Ports = [0] }, time, NullLinkLog.Instance);
        wifi.Start();
        await Eventually(() => wifi.Port is not null);
        await using var deck = await WifiTestDeck.ConnectAsync(wifi.Port!.Value);
        Assert.True(await deck.HandshakeAsync("dp-a1b2c3d4e5f6", key));
        await deck.SendAsync(Hello(transport: Transport.Wifi));
        Assert.NotNull(await deck.ReceiveAsync(Envelope.BodyOneofCase.HelloAck));

        var broken = wifi.ServerForTests!;
        broken.BreakListenerForTests();
        await Eventually(() => wifi.ServerForTests is { IsRunning: true } s && s != broken);
        await using var second = await WifiTestDeck.ConnectAsync(wifi.Port!.Value);
        Assert.True(await second.HandshakeAsync("dp-a1b2c3d4e5f6", key));
        // The deck that was already connected keeps its link.
        Assert.Equal(SendResult.Sent, await registry.SendAsync("dp-a1b2c3d4e5f6", new Envelope { ActivePage = new ActivePage { PageId = "p" } }));
        Assert.Equal("p", (await deck.ReceiveAsync(Envelope.BodyOneofCase.ActivePage))!.ActivePage.PageId);
    }

    private sealed class RecordingAdvertiser : IServiceAdvertiser
    {
        public readonly List<string> Calls = [];
        public void Advertise(string hostId, int port, IPAddress? address) { lock (Calls) Calls.Add($"advertise {hostId} {port} {address}"); }
        public void Withdraw() { lock (Calls) Calls.Add("withdraw"); }
    }
}

public class WifiSetupTests
{
    [Fact]
    public async Task SendsConfigOverUsbAndTurnsOff()
    {
        var keys = new MemoryLinkKeyStore();
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var wifi = new WifiHost(keys, registry, Host, new NoServiceAdvertiser(), () => IPAddress.Loopback,
            new WifiServerOptions { BindAddress = IPAddress.Loopback, Ports = [0] }, TimeProvider.System, NullLinkLog.Instance);
        wifi.Start();
        var setup = new WifiSetup(registry, keys, wifi, Host, () => IPAddress.Parse("192.168.1.20"), NullLinkLog.Instance);

        Assert.Equal(WifiSetupResult.NoCableLink, await setup.ConnectAsync("dp-a1b2c3d4e5f6", "Home", "secret123"));

        var usb = new MemoryChannel(LinkKind.Usb);
        var session = new HostSession(usb, Host, TimeProvider.System, NullLinkLog.Instance);
        registry.Track(session);
        session.Start();
        await usb.NextSentAsync();
        usb.Deliver(Hello());
        await usb.NextSentAsync();
        await Eventually(() => registry.Decks.Count == 1);

        Assert.Equal(WifiSetupResult.Invalid, await setup.ConnectAsync("dp-a1b2c3d4e5f6", "", "x"));
        Assert.Equal(WifiSetupResult.Sent, await setup.ConnectAsync("dp-a1b2c3d4e5f6", "Home", "secret123"));
        var config = (await usb.NextSentAsync()).WifiConfig;
        Assert.Equal(("Home", "secret123", Host.HostId, "192.168.1.20"), (config.Ssid, config.Password, config.HostId, config.HostAddress));
        Assert.Equal((uint)wifi.Port!.Value, config.Port);
        Assert.Equal(keys.Get("dp-a1b2c3d4e5f6"), config.LinkKey.ToByteArray());

        Assert.Equal(WifiSetupResult.Sent, await setup.TurnOffAsync("dp-a1b2c3d4e5f6"));
        var off = (await usb.NextSentAsync()).WifiConfig;
        Assert.Equal("", off.Ssid);
        Assert.True(off.LinkKey.IsEmpty);
        Assert.Null(keys.Get("dp-a1b2c3d4e5f6"));
        await Eventually(() => wifi.Port is null);
    }

    [Fact]
    public async Task FailedSendRestoresThePreviousKey()
    {
        var keys = new MemoryLinkKeyStore();
        var old = RandomNumberGenerator.GetBytes(32);
        keys.Set("dp-a1b2c3d4e5f6", old);
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var wifi = new WifiHost(keys, registry, Host, new NoServiceAdvertiser(), () => IPAddress.Loopback,
            new WifiServerOptions { BindAddress = IPAddress.Loopback, Ports = [0] }, TimeProvider.System, NullLinkLog.Instance);
        var setup = new WifiSetup(registry, keys, wifi, Host, () => IPAddress.Loopback, NullLinkLog.Instance);
        var usb = new MemoryChannel(LinkKind.Usb);
        var session = new HostSession(usb, Host, TimeProvider.System, NullLinkLog.Instance);
        registry.Track(session);
        session.Start();
        await usb.NextSentAsync();
        usb.Deliver(Hello());
        await usb.NextSentAsync();
        await Eventually(() => registry.Decks.Count == 1);
        usb.FailWrites = true;
        // Setting the deck up again fails: the deck still uses its old key, so the old key must stay.
        Assert.Equal(WifiSetupResult.SendFailed, await setup.ConnectAsync("dp-a1b2c3d4e5f6", "Home", "pw"));
        Assert.Equal(old, keys.Get("dp-a1b2c3d4e5f6"));
        Assert.Equal(["dp-a1b2c3d4e5f6"], keys.DeviceIds);
    }

    [Theory]
    [InlineData("Home", "", true)]
    [InlineData("", "secret", false)]
    [InlineData("12345678901234567890123456789012", "x", true)]           // 32 bytes
    [InlineData("123456789012345678901234567890123", "x", false)]         // 33 bytes
    [InlineData("ÄÖÜäöüßÄÖÜäöüßÄÖ", "x", true)]                           // 16 characters, 32 bytes
    [InlineData("ÄÖÜäöüßÄÖÜäöüßÄÖÜ", "x", false)]                         // 17 characters, 34 bytes
    public void SsidIsLimitedInUtf8Bytes(string ssid, string password, bool valid) =>
        Assert.Equal(valid, WifiSetup.IsValid(ssid, password));

    [Fact]
    public void PasswordIsLimitedInUtf8Bytes()
    {
        Assert.True(WifiSetup.IsValid("Home", new string('a', 64)));
        Assert.False(WifiSetup.IsValid("Home", new string('a', 65)));
        Assert.True(WifiSetup.IsValid("Home", new string('ä', 32)));   // 64 bytes
        Assert.False(WifiSetup.IsValid("Home", new string('ä', 33)));  // 66 bytes, 33 characters
    }

    [Theory]
    [InlineData(WifiSetupResult.NoCableLink, "wifi.needs_cable")]
    [InlineData(WifiSetupResult.SendFailed, "wifi.error.send")]
    [InlineData(WifiSetupResult.ListenerFailed, "wifi.error.listen")]
    [InlineData(WifiSetupResult.NoNetworkAddress, "wifi.error.listen")]
    [InlineData(WifiSetupResult.Invalid, null)]
    [InlineData(WifiSetupResult.Sent, null)]
    public void ErrorsUseTheSharedKeys(WifiSetupResult result, string? key) => Assert.Equal(key, WifiSetup.ResultKey(result));

    [Theory]
    [InlineData(WifiState.Connected, "wifi.state.connected")]
    [InlineData(WifiState.WrongPassword, "wifi.state.wrong_password")]
    [InlineData(WifiState.NetworkNotFound, "wifi.state.not_found")]
    [InlineData(WifiState.SearchingHost, "wifi.state.searching")]
    [InlineData(WifiState.Connecting, "wifi.state.connecting")]
    [InlineData(WifiState.Off, "wifi.state.off")]
    public void StatusKeysExistInTheCatalog(WifiState state, string key)
    {
        Assert.Equal(key, WifiSetup.StateKey(state));
        Assert.True(Core.Strings.BundledCatalogs()["en"].ContainsKey(key));
    }
}

public class KeyStoreTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "deckpult-test-" + Guid.NewGuid().ToString("N"));

    /// <summary>Stand-in for DPAPI: reversible, but not the identity, so plain keys never reach the file.</summary>
    private sealed class XorProtector : ISecretProtector
    {
        public byte[] Protect(byte[] plain) => [0x42, .. plain.Select(b => (byte)(b ^ 0x5A))];
        public byte[] Unprotect(byte[] data) =>
            data.Length > 0 && data[0] == 0x42 ? data[1..].Select(b => (byte)(b ^ 0x5A)).ToArray() : throw new CryptographicException("bad");
    }

    [Fact]
    public void KeysSurviveARestartAndAreNotStoredPlain()
    {
        var path = Path.Combine(_dir, "link-keys.json");
        var key = RandomNumberGenerator.GetBytes(32);
        var store = new FileLinkKeyStore(path, new XorProtector(), NullLinkLog.Instance);
        var changes = 0;
        store.Changed += () => changes++;
        store.Set("dp-a1b2c3d4e5f6", key);
        Assert.Equal(1, changes);
        Assert.DoesNotContain(Convert.ToBase64String(key), File.ReadAllText(path));

        var reopened = new FileLinkKeyStore(path, new XorProtector(), NullLinkLog.Instance);
        Assert.Equal(key, reopened.Get("dp-a1b2c3d4e5f6"));
        Assert.Equal(["dp-a1b2c3d4e5f6"], reopened.DeviceIds);
        reopened.Delete("dp-a1b2c3d4e5f6");
        Assert.Null(new FileLinkKeyStore(path, new XorProtector(), NullLinkLog.Instance).Get("dp-a1b2c3d4e5f6"));
    }

    [Fact]
    public void UnreadableKeyIsTreatedAsMissing()
    {
        var path = Path.Combine(_dir, "link-keys.json");
        Directory.CreateDirectory(_dir);
        File.WriteAllText(path, "{\"dp-a1b2c3d4e5f6\":\"AAAA\"}");
        Assert.Null(new FileLinkKeyStore(path, new XorProtector(), NullLinkLog.Instance).Get("dp-a1b2c3d4e5f6"));
        File.WriteAllText(path, "not json");
        Assert.Empty(new FileLinkKeyStore(path, new XorProtector(), NullLinkLog.Instance).DeviceIds);
    }

    [Fact]
    public void HostIdIsCreatedOnce()
    {
        var path = Path.Combine(_dir, "host-id");
        var id = HostIdFile.LoadOrCreate(path);
        Assert.True(Guid.TryParse(id, out _));
        Assert.Equal(id, HostIdFile.LoadOrCreate(path));
    }

    public void Dispose()
    {
        if (Directory.Exists(_dir)) Directory.Delete(_dir, true);
    }
}

public class WebSocketUpgradeTests
{
    private const string Good = "GET /deck HTTP/1.1\r\nHost: 192.168.1.20:47800\r\nUpgrade: websocket\r\nConnection: keep-alive, Upgrade\r\n"
        + "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";

    [Fact]
    public void AcceptsAPlainUpgradeAndComputesTheRfcAcceptValue()
    {
        Assert.Equal(UpgradeOutcome.Accept, WebSocketUpgrade.Check(Good, "/deck", out var key));
        // RFC 6455, section 1.3 example.
        Assert.Equal("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=", WebSocketUpgrade.AcceptValue(key!));
    }

    [Theory]
    [InlineData("Origin: http://example.com\r\n", UpgradeOutcome.Forbidden)]
    [InlineData("origin: null\r\n", UpgradeOutcome.Forbidden)]
    [InlineData("Sec-WebSocket-Origin: x\r\n", UpgradeOutcome.Forbidden)]
    [InlineData("Host: duplicate\r\n", UpgradeOutcome.BadRequest)]
    public void RefusesExtraHeaders(string extra, UpgradeOutcome expected) =>
        Assert.Equal(expected, WebSocketUpgrade.Check(Good.Replace("\r\n\r\n", "\r\n" + extra + "\r\n"), "/deck", out _));

    [Theory]
    [InlineData("GET / HTTP/1.1", UpgradeOutcome.NotFound)]
    [InlineData("GET /deck/ HTTP/1.1", UpgradeOutcome.NotFound)]
    [InlineData("GET /DECK HTTP/1.1", UpgradeOutcome.NotFound)]
    [InlineData("POST /deck HTTP/1.1", UpgradeOutcome.BadRequest)]
    [InlineData("GET /deck HTTP/1.0", UpgradeOutcome.BadRequest)]
    public void RefusesOtherRequests(string line, UpgradeOutcome expected) =>
        Assert.Equal(expected, WebSocketUpgrade.Check(Good.Replace("GET /deck HTTP/1.1", line), "/deck", out _));

    [Theory]
    [InlineData("Sec-WebSocket-Version: 13", "Sec-WebSocket-Version: 8")]
    [InlineData("Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==", "Sec-WebSocket-Key: c2hvcnQ=")]
    [InlineData("Upgrade: websocket", "Upgrade: h2c")]
    [InlineData("Connection: keep-alive, Upgrade", "Connection: keep-alive")]
    public void RefusesBrokenUpgrades(string from, string to) =>
        Assert.Equal(UpgradeOutcome.BadRequest, WebSocketUpgrade.Check(Good.Replace(from, to), "/deck", out _));

    [Fact]
    public async Task HeadLongerThanTheLimitIsNotRead()
    {
        using var stream = new MemoryStream(Encoding.ASCII.GetBytes("GET /deck HTTP/1.1\r\nX: " + new string('a', 9000) + "\r\n\r\n"));
        Assert.Null(await WebSocketUpgrade.ReadHeadAsync(stream, 8192, CancellationToken.None));
    }
}

public class LocalAddressTests
{
    private static InterfaceCandidate C(string name, string address, NetworkInterfaceType type = NetworkInterfaceType.Ethernet,
        bool gateway = true, bool route = false, bool up = true, string description = "") =>
        new(name, description, type, up, IPAddress.Parse(address), gateway, route);

    [Fact]
    public void PrefersTheRealLanOverVirtualAdapters()
    {
        var chosen = LocalAddress.Choose([
            C("vEthernet (WSL)", "172.28.0.1", description: "Hyper-V Virtual Ethernet Adapter"),
            C("VirtualBox Host-Only Network", "192.168.56.1", gateway: false),
            C("Ethernet 3", "10.8.0.2", description: "TAP-Windows Adapter V9", route: true),
            C("Wi-Fi", "192.168.1.20", NetworkInterfaceType.Wireless80211),
        ]);
        Assert.Equal(IPAddress.Parse("192.168.1.20"), chosen);
    }

    [Fact]
    public void SkipsLinkLocalDownAndPublicAddresses()
    {
        Assert.Null(LocalAddress.Choose([
            C("Ethernet", "169.254.10.2"),
            C("Wi-Fi", "192.168.1.20", NetworkInterfaceType.Wireless80211, up: false),
            C("Ethernet 2", "8.8.8.8"),
            C("Loopback", "127.0.0.1", NetworkInterfaceType.Loopback),
        ]));
    }

    [Fact]
    public void PrefersGatewayThenDefaultRoute()
    {
        Assert.Equal(IPAddress.Parse("192.168.0.5"), LocalAddress.Choose([
            C("Ethernet 2", "10.0.0.5", gateway: false),
            C("Ethernet", "192.168.0.5"),
        ]));
        Assert.Equal(IPAddress.Parse("10.0.0.5"), LocalAddress.Choose([
            C("Ethernet", "192.168.0.5"),
            C("Ethernet 2", "10.0.0.5", route: true),
        ]));
    }
}
