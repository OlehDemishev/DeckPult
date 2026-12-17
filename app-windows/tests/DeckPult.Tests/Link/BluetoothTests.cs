using System.Net;
using System.Threading.Channels;
using DeckPult.Core.Bluetooth;
using DeckPult.Core.Link;
using DeckPult.Core.Usb;
using DeckPult.Core.Wifi;
using DeckPult.Protocol;
using Google.Protobuf;
using static DeckPult.Tests.Link.TestData;

namespace DeckPult.Tests.Link;

/// <summary>
/// A deck's data service as the host sees it: takes the host's RX pieces, answers like the firmware (Hello on seq 1,
/// Pong on Ping) and sends its own frames as TX notifications cut into pieces of random size (seeded, so repeatable).
/// </summary>
internal sealed class FakeBleDeck : IBluetoothConnection
{
    private readonly object _gate = new();
    private readonly UsbFrameDecoder _decoder = new();
    private readonly Queue<byte[]> _decoded = new();
    private readonly Random _random;
    private readonly IBluetoothReceiver _receiver;
    private readonly string _deviceId;
    private uint _seq;
    private int _writesInFlight;

    public FakeBleDeck(IBluetoothReceiver receiver, string deviceId = "dp-a1b2c3d4e5f6", int seed = 1, int attMtu = 23)
    {
        _receiver = receiver;
        _deviceId = deviceId;
        _random = new Random(seed);
        AttMtu = attMtu;
        _decoder.Envelope = _decoded.Enqueue;
    }

    public readonly Channel<Envelope> Received = Channel.CreateUnbounded<Envelope>();
    public readonly List<int> WriteSizes = [];
    public bool AnswerOpening { get; set; } = true;
    public volatile bool Gone;
    public bool Disposed { get; private set; }
    public int MaxWritesInFlight { get; private set; }

    /// <summary>Back-pressure: while set, every write waits until the test releases it.</summary>
    public SemaphoreSlim? Gate { get; set; }

    /// <summary>Notifications to drop (by index, counted from 0), as if the radio lost them.</summary>
    public HashSet<int> DropPieces { get; } = [];
    private int _pieceIndex;

    public string Description => "fake " + _deviceId;
    public int AttMtu { get; set; }

    public async ValueTask WriteAsync(ReadOnlyMemory<byte> piece, CancellationToken cancellationToken)
    {
        var inFlight = Interlocked.Increment(ref _writesInFlight);
        try
        {
            lock (_gate) MaxWritesInFlight = Math.Max(MaxWritesInFlight, inFlight);
            if (Gone || Disposed) throw new IOException("not connected");
            if (Gate is { } gate) await gate.WaitAsync(cancellationToken);
            if (Gone || Disposed) throw new IOException("not connected");
            List<Envelope> envelopes = [];
            lock (_gate)
            {
                WriteSizes.Add(piece.Length);
                _decoder.Feed(piece.Span);
                while (_decoded.TryDequeue(out var bytes)) envelopes.Add(Envelope.Parser.ParseFrom(bytes));
            }
            foreach (var envelope in envelopes)
            {
                Received.Writer.TryWrite(envelope);
                if (envelope.Seq == 1 && AnswerOpening)
                {
                    lock (_gate) _seq = 0;
                    SendToHost(Hello(_deviceId, seq: 0, transport: Transport.Ble));
                }
                else if (envelope.BodyCase == Envelope.BodyOneofCase.Ping && envelope.Seq != 1)
                {
                    SendToHost(new Envelope { Pong = new Pong { TimestampMs = envelope.Ping.TimestampMs } });
                }
            }
        }
        finally
        {
            Interlocked.Decrement(ref _writesInFlight);
        }
    }

    public void SendToHost(Envelope envelope)
    {
        lock (_gate)
        {
            envelope.Seq = ++_seq;
            SendBytes(UsbFrame.Encode(envelope.ToByteArray()));
        }
    }

    /// <summary>Raw bytes as notifications of random size (1 .. ATT MTU - 3).</summary>
    public void SendBytes(byte[] bytes)
    {
        lock (_gate)
        {
            var max = BluetoothEnvelopeChannel.MaxPiece(AttMtu);
            for (var offset = 0; offset < bytes.Length;)
            {
                var size = Math.Min(_random.Next(1, max + 1), bytes.Length - offset);
                if (!DropPieces.Contains(_pieceIndex++)) _receiver.OnPiece(bytes.AsSpan(offset, size));
                offset += size;
            }
        }
    }

    /// <summary>The system's connection ended (deck off, out of range, adapter off).</summary>
    public void Disconnect()
    {
        Gone = true;
        _receiver.OnLost("disconnected");
    }

    public ValueTask DisposeAsync()
    {
        Disposed = true;
        return ValueTask.CompletedTask;
    }
}

/// <summary>Paired decks as the system reports them, with switches for connection, adapter and failures.</summary>
internal sealed class FakeBluetooth : IBluetoothProvider
{
    private readonly object _gate = new();
    private readonly Dictionary<string, (string DeviceId, bool Connected)> _devices = new();
    private readonly Dictionary<string, List<FakeBleDeck>> _opened = new();

    public event Action? DevicesChanged;

    /// <summary>The system cannot be asked at all (no Bluetooth API, radio driver broken).</summary>
    public bool ListingFails { get; set; }
    public bool AdapterOn { get; set; } = true;
    public Func<string, bool> OpenFails { get; set; } = _ => false;
    public Action<FakeBleDeck>? Configure { get; set; }
    public int Seed { get; set; } = 7;

    public void Pair(string id, string deviceId, bool connected = true)
    {
        lock (_gate) _devices[id] = (deviceId, connected);
        DevicesChanged?.Invoke();
    }

    public void SetConnected(string id, bool connected)
    {
        FakeBleDeck? live;
        lock (_gate)
        {
            _devices[id] = (_devices[id].DeviceId, connected);
            live = connected ? null : Latest(id);
        }
        if (live is { Gone: false }) live.Disconnect();
        DevicesChanged?.Invoke();
    }

    /// <summary>Radio switched off: every connection ends, devices stay paired.</summary>
    public void SetAdapter(bool on)
    {
        List<FakeBleDeck> live;
        lock (_gate)
        {
            AdapterOn = on;
            live = on ? [] : _opened.Values.Select(l => l[^1]).Where(d => !d.Gone).ToList();
        }
        foreach (var deck in live) deck.Disconnect();
        DevicesChanged?.Invoke();
    }

    public IReadOnlyList<BluetoothDeviceInfo> GetDevices()
    {
        if (ListingFails) throw new BluetoothUnavailableException("no Bluetooth");
        lock (_gate)
            return _devices.Select(d => new BluetoothDeviceInfo(d.Key, "deck " + d.Key, AdapterOn && d.Value.Connected)).ToList();
    }

    public Task<IBluetoothConnection> OpenAsync(string deviceId, IBluetoothReceiver receiver, CancellationToken cancellationToken)
    {
        lock (_gate)
        {
            if (!_opened.TryGetValue(deviceId, out var list)) _opened[deviceId] = list = [];
            if (OpenFails(deviceId) || !AdapterOn || !_devices[deviceId].Connected)
            {
                list.Add(new FakeBleDeck(receiver) { Gone = true });
                throw new IOException("unreachable");
            }
            var deck = new FakeBleDeck(receiver, _devices[deviceId].DeviceId, Seed + list.Count);
            Configure?.Invoke(deck);
            list.Add(deck);
            return Task.FromResult<IBluetoothConnection>(deck);
        }
    }

    public int OpenCount(string id)
    {
        lock (_gate) return _opened.TryGetValue(id, out var list) ? list.Count : 0;
    }

    public FakeBleDeck? Latest(string id)
    {
        lock (_gate) return _opened.TryGetValue(id, out var list) && list.Count > 0 ? list[^1] : null;
    }
}

public class BluetoothChannelTests
{
    private static (BluetoothEnvelopeChannel Channel, FakeBleDeck Deck) Open(int seed = 1, int attMtu = 23)
    {
        var channel = new BluetoothEnvelopeChannel("test", NullLinkLog.Instance);
        var deck = new FakeBleDeck(channel, seed: seed, attMtu: attMtu);
        channel.Attach(deck);
        return (channel, deck);
    }

    private static async Task<Envelope> Next(BluetoothEnvelopeChannel channel)
    {
        using var cts = new CancellationTokenSource(5000);
        var bytes = await channel.ReceiveAsync(cts.Token);
        Assert.NotNull(bytes);
        return Envelope.Parser.ParseFrom(bytes);
    }

    private static Envelope Big(int bytes) => new()
    {
        Seq = 9,
        WifiConfig = new WifiConfig { Ssid = new string('s', 10), HostAddress = new string('h', bytes) },
    };

    [Theory]
    [InlineData(1, 23)]
    [InlineData(2, 185)]
    [InlineData(3, 247)]
    [InlineData(4, 517)]
    public async Task RandomPieceSizesFromTheDeckReassemble(int seed, int mtu)
    {
        var (channel, deck) = Open(seed, mtu);
        for (uint i = 1; i <= 20; i++) deck.SendToHost(KeyEvent(0));
        deck.SendToHost(new Envelope { WifiStatus = new WifiStatus { Ssid = new string('x', 32) } });
        for (uint i = 1; i <= 20; i++)
        {
            var e = await Next(channel);
            Assert.Equal((i, "k3"), (e.Seq, e.KeyEvent.KeyId));
        }
        Assert.Equal(new string('x', 32), (await Next(channel)).WifiStatus.Ssid);
        Assert.Equal(0, channel.IgnoredPieces);
    }

    [Theory]
    [InlineData(23)]
    [InlineData(247)]
    [InlineData(517)]
    public async Task HostPiecesNeverExceedMtuMinusThree(int mtu)
    {
        var (channel, deck) = Open(attMtu: mtu);
        deck.AnswerOpening = false;
        var envelope = Big(3000);
        await channel.SendAsync(envelope.ToByteArray(), CancellationToken.None);
        Assert.All(deck.WriteSizes, size => Assert.InRange(size, 1, mtu - 3));
        Assert.Equal(UsbFrame.Encode(envelope.ToByteArray()).Length, deck.WriteSizes.Sum());
        Assert.Equal(envelope, await deck.Received.Reader.ReadAsync());
    }

    [Fact]
    public async Task MtuChangeInTheMiddleOfAFrameIsFollowed()
    {
        var (channel, deck) = Open(attMtu: 247);
        deck.AnswerOpening = false;
        deck.Gate = new SemaphoreSlim(0);
        var envelope = Big(2000);
        var send = channel.SendAsync(envelope.ToByteArray(), CancellationToken.None).AsTask();
        deck.Gate.Release(3);
        await Eventually(() => deck.WriteSizes.Count == 3);
        deck.AttMtu = 23;
        deck.Gate.Release(1000);
        await send;
        Assert.Equal(new[] { 244, 244, 244 }, deck.WriteSizes.Take(3));
        Assert.All(deck.WriteSizes.Skip(4), size => Assert.True(size <= 20));
        Assert.Equal(envelope, await deck.Received.Reader.ReadAsync());
    }

    [Fact]
    public async Task LostPieceCostsOnlyItsFrame()
    {
        var (channel, _) = Open();
        var first = UsbFrame.Encode(KeyEvent(1).ToByteArray());
        var second = UsbFrame.Encode(KeyEvent(2).ToByteArray());
        var third = UsbFrame.Encode(KeyEvent(3).ToByteArray());
        channel.OnPiece(first);
        channel.OnPiece(second.AsSpan(0, 4));
        // second[4..8] is lost: the rest of frame 2 fails its check, frame 3 is fine.
        channel.OnPiece(second.AsSpan(8));
        channel.OnPiece(third);
        Assert.Equal(1u, (await Next(channel)).Seq);
        Assert.Equal(3u, (await Next(channel)).Seq);
        Assert.Equal(1, channel.IgnoredPieces);

        // Losing the zeros between two frames merges them: both are lost, the stream recovers at the next zero.
        var a = UsbFrame.Encode(KeyEvent(4).ToByteArray());
        var b = UsbFrame.Encode(KeyEvent(5).ToByteArray());
        var c = UsbFrame.Encode(KeyEvent(6).ToByteArray());
        channel.OnPiece(a.AsSpan(0, a.Length - 1));
        channel.OnPiece(b.AsSpan(1));
        channel.OnPiece(c);
        Assert.Equal(6u, (await Next(channel)).Seq);
        Assert.Equal(2, channel.IgnoredPieces);
    }

    [Theory]
    [InlineData(11, 3)]
    [InlineData(12, 17)]
    [InlineData(13, 18)]
    public async Task RandomLostNotificationNeverYieldsAWrongEnvelope(int seed, int lost)
    {
        var (channel, deck) = Open(seed, attMtu: 23);
        deck.DropPieces.Add(lost);
        for (var i = 0; i < 10; i++) deck.SendToHost(KeyEvent(0));
        channel.OnLost("end");
        var seqs = new List<uint>();
        while (await channel.ReceiveAsync(CancellationToken.None) is { } bytes)
        {
            var e = Envelope.Parser.ParseFrom(bytes);
            Assert.Equal("k3", e.KeyEvent.KeyId);
            seqs.Add(e.Seq);
        }
        // One lost notification costs one frame, or two if it carried the zero between them.
        Assert.InRange(seqs.Count, 8, 9);
        Assert.Equal(seqs.Order(), seqs);
    }

    [Fact]
    public async Task BackPressureKeepsOneWriteInFlightAndWaits()
    {
        var (channel, deck) = Open(attMtu: 23);
        deck.AnswerOpening = false;
        deck.Gate = new SemaphoreSlim(0);
        var envelope = Big(LinkLimits.MaxEnvelopeBytes - 100);
        Assert.True(envelope.CalculateSize() <= LinkLimits.MaxEnvelopeBytes);
        var send = channel.SendAsync(envelope.ToByteArray(), CancellationToken.None).AsTask();
        for (var i = 1; i <= 10; i++)
        {
            deck.Gate.Release();
            var expected = i;
            await Eventually(() => deck.WriteSizes.Count == expected);
            Assert.False(send.IsCompleted);
        }
        Assert.Equal(1, deck.MaxWritesInFlight);
        // A second writer while one frame is under way is a bug in the caller, not a second queue.
        await Assert.ThrowsAsync<InvalidOperationException>(() => channel.SendAsync(new byte[] { 1 }, CancellationToken.None).AsTask());
        deck.Gate.Release(100_000);
        await send.WaitAsync(TimeSpan.FromSeconds(10));
        Assert.Equal(1, deck.MaxWritesInFlight);
        Assert.Equal(envelope, await deck.Received.Reader.ReadAsync());
    }

    [Fact]
    public async Task StalledStackIsCancelledByTheCaller()
    {
        var (channel, deck) = Open();
        deck.Gate = new SemaphoreSlim(0);
        using var cts = new CancellationTokenSource();
        var send = channel.SendAsync(Big(500).ToByteArray(), cts.Token).AsTask();
        cts.Cancel();
        await Assert.ThrowsAnyAsync<OperationCanceledException>(() => send);
    }

    [Fact]
    public async Task DisconnectMidFrameEndsBothDirections()
    {
        var (channel, deck) = Open(attMtu: 23);
        var frame = UsbFrame.Encode(Big(200).ToByteArray());
        channel.OnPiece(frame.AsSpan(0, frame.Length / 2));
        deck.Disconnect();
        channel.OnPiece(frame.AsSpan(frame.Length / 2)); // late notification after the loss: ignored
        Assert.Null(await channel.ReceiveAsync(CancellationToken.None));
        Assert.Equal("disconnected", channel.LostReason);

        // Host side: the link drops while a frame is half written.
        var (channel2, deck2) = Open(attMtu: 23);
        deck2.AnswerOpening = false;
        deck2.Gate = new SemaphoreSlim(0);
        var send = channel2.SendAsync(Big(500).ToByteArray(), CancellationToken.None).AsTask();
        deck2.Gate.Release(5);
        await Eventually(() => deck2.WriteSizes.Count == 5);
        deck2.Disconnect();
        deck2.Gate.Release(1000);
        await Assert.ThrowsAsync<IOException>(() => send);
        await channel2.DisposeAsync();
        Assert.True(deck2.Disposed);
    }

    [Fact]
    public async Task FloodingDeckIsDroppedInsteadOfBuffered()
    {
        var (channel, deck) = Open(attMtu: 247);
        for (var i = 0; i < BluetoothEnvelopeChannel.MaxQueuedEnvelopes + 5; i++) deck.SendToHost(KeyEvent(0));
        for (var i = 0; i < BluetoothEnvelopeChannel.MaxQueuedEnvelopes; i++) Assert.NotNull(await channel.ReceiveAsync(CancellationToken.None));
        Assert.Null(await channel.ReceiveAsync(CancellationToken.None));
    }

    [Fact]
    public void NonFrameBytesAreIgnored()
    {
        var (channel, _) = Open();
        channel.OnPiece("I (123) boot\n"u8);
        channel.OnPiece([0x00, 0x05, 0x01, 0x00]);
        Assert.Equal(2, channel.IgnoredPieces);
    }
}

public class BluetoothSessionTests
{
    [Fact]
    public async Task OpensLikeUsbWithPingSeq1AndHelloAckSeq2()
    {
        var channel = new BluetoothEnvelopeChannel("test", NullLinkLog.Instance);
        var deck = new FakeBleDeck(channel, seed: 3, attMtu: 23);
        channel.Attach(deck);
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var session = new HostSession(channel, Host, TimeProvider.System, NullLinkLog.Instance);
        registry.Track(session);
        session.Start();
        using var cts = new CancellationTokenSource(5000);
        var opening = await deck.Received.Reader.ReadAsync(cts.Token);
        Assert.Equal((1u, Envelope.BodyOneofCase.Ping), (opening.Seq, opening.BodyCase));
        var ack = await deck.Received.Reader.ReadAsync(cts.Token);
        Assert.Equal((2u, Envelope.BodyOneofCase.HelloAck), (ack.Seq, ack.BodyCase));
        await Eventually(() => registry.Find("dp-a1b2c3d4e5f6")?.ActiveLink == LinkKind.Bluetooth);
        await session.DisposeAsync();
        Assert.True(deck.Disposed);
    }

    [Fact]
    public void CoreTreatsBluetoothLikeUsb()
    {
        var core = new SessionCore(LinkKind.Bluetooth, Host);
        var t0 = DateTimeOffset.UnixEpoch.AddDays(20000);
        core.Start(t0);
        Assert.Equal(1u, core.DequeueOutgoing()!.Seq);
        for (var s = 1; s <= 4; s++)
        {
            core.Tick(t0.AddSeconds(s));
            var ping = core.DequeueOutgoing()!;
            Assert.Equal((1u, Envelope.BodyOneofCase.Ping), (ping.Seq, ping.BodyCase));
        }
        core.Tick(t0.AddSeconds(5));
        Assert.Equal((SessionState.Closed, CloseReason.NoHello), (core.State, core.CloseReason));
    }
}

public class BluetoothLinkManagerTests
{
    private const string DeckA = "BluetoothLE#aa";
    private const string DeckB = "BluetoothLE#bb";

    /// <summary>
    /// Moves fake time forward in small steps until <paramref name="condition"/> holds. The loops of the code under test
    /// run on the thread pool, so time is only advanced again after they had a chance to react.
    /// </summary>
    private static async Task PumpUntil(FakeTimeProvider time, Func<bool> condition, TimeSpan step, int maxSteps = 400)
    {
        for (var i = 0; i < maxSteps; i++)
        {
            if (condition()) return;
            time.Advance(step);
            await Task.Delay(2);
        }
        Assert.True(condition(), "condition not reached");
    }

    [Fact]
    public async Task ConnectedDeckIsFoundAndShown()
    {
        var time = new FakeTimeProvider();
        var bt = new FakeBluetooth();
        bt.Pair(DeckA, "dp-a1b2c3d4e5f6");
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new BluetoothLinkManager(bt, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => registry.Find("dp-a1b2c3d4e5f6")?.ActiveLink == LinkKind.Bluetooth);
        Assert.Equal(BluetoothDeckState.Active, manager.StateOf(DeckA));

        // Messages both ways.
        var got = Channel.CreateUnbounded<DeckMessage>();
        registry.MessageReceived += m => got.Writer.TryWrite(m);
        bt.Latest(DeckA)!.SendToHost(KeyEvent(0));
        using var cts = new CancellationTokenSource(5000);
        Assert.Equal(LinkKind.Bluetooth, (await got.Reader.ReadAsync(cts.Token)).Link);
        Assert.Equal(SendResult.Sent, await registry.SendAsync("dp-a1b2c3d4e5f6", new Envelope { ActivePage = new ActivePage { PageId = "p" } }));
        Envelope page;
        do page = await bt.Latest(DeckA)!.Received.Reader.ReadAsync(cts.Token);
        while (page.BodyCase != Envelope.BodyOneofCase.ActivePage);
        Assert.Equal("p", page.ActivePage.PageId);
    }

    [Fact]
    public async Task DisconnectedDeckIsNotOpened()
    {
        var time = new FakeTimeProvider();
        var bt = new FakeBluetooth();
        bt.Pair(DeckA, "dp-a1b2c3d4e5f6", connected: false);
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new BluetoothLinkManager(bt, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await manager.RescanAsync();
        Assert.Equal(0, bt.OpenCount(DeckA));
        bt.SetConnected(DeckA, true);
        await Eventually(() => registry.Decks.Count == 1);
    }

    [Fact]
    public async Task NoHelloUnsubscribesAndRetriesAfter30SecondsOrOnReconnect()
    {
        var time = new FakeTimeProvider();
        var bt = new FakeBluetooth { Configure = deck => deck.AnswerOpening = false };
        bt.Pair(DeckA, "dp-a1b2c3d4e5f6");
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new BluetoothLinkManager(bt, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => manager.StateOf(DeckA) == BluetoothDeckState.Active);
        var first = bt.Latest(DeckA)!;
        var start = time.GetUtcNow();

        await PumpUntil(time, () => manager.StateOf(DeckA) == BluetoothDeckState.Waiting, TimeSpan.FromMilliseconds(250));
        Assert.True(first.Disposed); // unsubscribed and released
        var pings = Drain(first);
        Assert.InRange(pings.Count, 2, 5); // seq 1 once per second until the 5 s are up
        Assert.All(pings, p => Assert.Equal((1u, Envelope.BodyOneofCase.Ping), (p.Seq, p.BodyCase)));
        var retryAt = manager.RetryAtOf(DeckA)!.Value;
        Assert.InRange(retryAt - start, TimeSpan.FromSeconds(35), TimeSpan.FromSeconds(40));

        // Not before 30 s, however often the system reports changes.
        time.Advance(retryAt - time.GetUtcNow() - TimeSpan.FromSeconds(1));
        await manager.RescanAsync();
        Assert.Equal(1, bt.OpenCount(DeckA));
        time.Advance(TimeSpan.FromSeconds(1));
        await manager.RescanAsync();
        Assert.Equal(2, bt.OpenCount(DeckA));

        // Second failure, then the deck reconnects: tried again at once.
        await PumpUntil(time, () => manager.StateOf(DeckA) == BluetoothDeckState.Waiting, TimeSpan.FromMilliseconds(250));
        bt.SetConnected(DeckA, false);
        await Eventually(() => manager.StateOf(DeckA) == BluetoothDeckState.Disconnected);
        bt.SetConnected(DeckA, true);
        await Eventually(() => bt.OpenCount(DeckA) == 3);
        Assert.Empty(registry.Decks);
    }

    [Fact]
    public async Task OpenFailureWaits30Seconds()
    {
        var time = new FakeTimeProvider();
        var fail = true;
        var bt = new FakeBluetooth { OpenFails = _ => Volatile.Read(ref fail) };
        bt.Pair(DeckA, "dp-a1b2c3d4e5f6");
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new BluetoothLinkManager(bt, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => manager.StateOf(DeckA) == BluetoothDeckState.Waiting);
        Volatile.Write(ref fail, false);
        time.Advance(TimeSpan.FromSeconds(29));
        await manager.RescanAsync();
        Assert.Equal(1, bt.OpenCount(DeckA));
        time.Advance(TimeSpan.FromSeconds(1));
        await manager.RescanAsync();
        await Eventually(() => registry.Decks.Count == 1);
    }

    [Fact]
    public async Task EstablishedLinkThatDiesIsRetriedSooner()
    {
        var time = new FakeTimeProvider();
        var bt = new FakeBluetooth();
        bt.Pair(DeckA, "dp-a1b2c3d4e5f6");
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new BluetoothLinkManager(bt, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => registry.Decks.Count == 1);
        // Services changed after a firmware update: the platform reports the subscription lost, the system connection stays.
        bt.Latest(DeckA)!.Disconnect();
        await Eventually(() => manager.StateOf(DeckA) == BluetoothDeckState.Waiting);
        Assert.Equal(TimeSpan.FromSeconds(5), manager.RetryAtOf(DeckA)!.Value - time.GetUtcNow());
        time.Advance(TimeSpan.FromSeconds(5));
        await manager.RescanAsync();
        await Eventually(() => registry.Decks.Count == 1 && bt.OpenCount(DeckA) == 2);
    }

    [Fact]
    public async Task AdapterOffAndOn()
    {
        var time = new FakeTimeProvider();
        var bt = new FakeBluetooth();
        bt.Pair(DeckA, "dp-a1b2c3d4e5f6");
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new BluetoothLinkManager(bt, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => registry.Decks.Count == 1);
        var first = bt.Latest(DeckA)!;

        bt.SetAdapter(false);
        await Eventually(() => registry.Decks.Count == 0 && manager.StateOf(DeckA) == BluetoothDeckState.Disconnected);
        Assert.True(first.Disposed);
        await manager.RescanAsync();
        Assert.Equal(1, bt.OpenCount(DeckA));

        bt.SetAdapter(true);
        await Eventually(() => registry.Decks.Count == 1);
        Assert.Equal(2, bt.OpenCount(DeckA));
    }

    [Fact]
    public async Task TwoDecksAreIndependent()
    {
        var time = new FakeTimeProvider();
        var bt = new FakeBluetooth();
        bt.Pair(DeckA, "dp-aaaaaaaaaaaa");
        bt.Pair(DeckB, "dp-bbbbbbbbbbbb");
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new BluetoothLinkManager(bt, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => registry.Decks.Count == 2);
        Assert.All(registry.Decks, d => Assert.Equal(LinkKind.Bluetooth, d.ActiveLink));

        Assert.Equal(SendResult.Sent, await registry.SendAsync("dp-bbbbbbbbbbbb", new Envelope { ActivePage = new ActivePage { PageId = "b" } }));
        await Eventually(() => bt.Latest(DeckB)!.Received.Reader.Count >= 3); // ping, HelloAck, page
        Assert.DoesNotContain(Drain(bt.Latest(DeckA)!), e => e.BodyCase == Envelope.BodyOneofCase.ActivePage);

        bt.SetConnected(DeckA, false);
        await Eventually(() => registry.Decks.Count == 1);
        Assert.Equal("dp-bbbbbbbbbbbb", registry.Decks[0].DeviceId);
    }

    private static List<Envelope> Drain(FakeBleDeck deck)
    {
        var list = new List<Envelope>();
        while (deck.Received.Reader.TryRead(out var e)) list.Add(e);
        return list;
    }

    [Fact]
    public async Task MissingBluetoothIsHarmless()
    {
        var time = new FakeTimeProvider();
        var bt = new FakeBluetooth { ListingFails = true };
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new BluetoothLinkManager(bt, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await manager.RescanAsync();
        time.Advance(TimeSpan.FromSeconds(30));
        await manager.RescanAsync();

        // USB in the same registry is untouched.
        var usb = new MemoryChannel(LinkKind.Usb);
        var session = new HostSession(usb, Host, TimeProvider.System, NullLinkLog.Instance);
        registry.Track(session);
        session.Start();
        await usb.NextSentAsync();
        usb.Deliver(Hello());
        await usb.NextSentAsync();
        await Eventually(() => registry.Decks.Count == 1);

        // Bluetooth appears later (driver installed, adapter plugged in).
        bt.Pair(DeckA, "dp-a1b2c3d4e5f6");
        bt.ListingFails = false;
        time.Advance(LinkLimits.BluetoothRescanInterval);
        await Eventually(() => registry.Find("dp-a1b2c3d4e5f6")!.Links.Count == 2);
        Assert.Equal(LinkKind.Usb, registry.Find("dp-a1b2c3d4e5f6")!.ActiveLink);
    }

    [Fact]
    public async Task SuspendReleasesAndResumeReopens()
    {
        var time = new FakeTimeProvider();
        var bt = new FakeBluetooth();
        bt.Pair(DeckA, "dp-a1b2c3d4e5f6");
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new BluetoothLinkManager(bt, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => registry.Decks.Count == 1);
        await manager.SuspendAsync();
        Assert.True(bt.Latest(DeckA)!.Disposed);
        await Eventually(() => registry.Decks.Count == 0);
        manager.Resume();
        await Eventually(() => registry.Decks.Count == 1);
        Assert.Equal(2, bt.OpenCount(DeckA));
    }

    [Fact]
    public async Task DisposeReleasesEverything()
    {
        var bt = new FakeBluetooth();
        bt.Pair(DeckA, "dp-aaaaaaaaaaaa");
        bt.Pair(DeckB, "dp-bbbbbbbbbbbb");
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var manager = new BluetoothLinkManager(bt, registry, Host, new FakeTimeProvider(), NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => registry.Decks.Count == 2);
        await manager.DisposeAsync();
        Assert.True(bt.Latest(DeckA)!.Disposed);
        Assert.True(bt.Latest(DeckB)!.Disposed);
    }
}

public class BluetoothFailoverTests
{
    [Fact]
    public async Task PriorityIsUsbThenBluetoothThenWifiAndFailoverFollowsIt()
    {
        var time = new FakeTimeProvider();
        var bt = new FakeBluetooth();
        var registry = new DeckRegistry(NullLinkLog.Instance);
        const string id = "dp-a1b2c3d4e5f6";

        var wifi = new MemoryChannel(LinkKind.Wifi);
        var wifiSession = new HostSession(wifi, Host, TimeProvider.System, NullLinkLog.Instance, id);
        registry.Track(wifiSession);
        wifiSession.Start();
        wifi.Deliver(Hello(id));
        await wifi.NextSentAsync();
        await Eventually(() => registry.Find(id)?.ActiveLink == LinkKind.Wifi);

        await using var manager = new BluetoothLinkManager(bt, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        bt.Pair("BluetoothLE#aa", id);
        await Eventually(() => registry.Find(id)?.ActiveLink == LinkKind.Bluetooth);

        var usb = new MemoryChannel(LinkKind.Usb);
        var usbSession = new HostSession(usb, Host, TimeProvider.System, NullLinkLog.Instance);
        registry.Track(usbSession);
        usbSession.Start();
        await usb.NextSentAsync();
        usb.Deliver(Hello(id));
        await usb.NextSentAsync();
        await Eventually(() => registry.Find(id)?.ActiveLink == LinkKind.Usb);
        Assert.Equal([LinkKind.Usb, LinkKind.Bluetooth, LinkKind.Wifi], registry.Find(id)!.Links);

        // USB unplugged: Bluetooth carries on.
        usb.End();
        await Eventually(() => registry.Find(id)?.ActiveLink == LinkKind.Bluetooth);
        Assert.Equal(SendResult.Sent, await registry.SendAsync(id, new Envelope { ActivePage = new ActivePage { PageId = "bt" } }));
        using var cts = new CancellationTokenSource(5000);
        Envelope page;
        do page = await bt.Latest("BluetoothLE#aa")!.Received.Reader.ReadAsync(cts.Token);
        while (page.BodyCase != Envelope.BodyOneofCase.ActivePage);
        Assert.Equal("bt", page.ActivePage.PageId);
        Assert.DoesNotContain(wifi.DrainSent(), e => e.BodyCase == Envelope.BodyOneofCase.ActivePage);

        // Deck walks out of Bluetooth range: Wi-Fi carries on.
        bt.SetConnected("BluetoothLE#aa", false);
        await Eventually(() => registry.Find(id)?.ActiveLink == LinkKind.Wifi);
        Assert.Equal(SendResult.Sent, await registry.SendAsync(id, new Envelope { ActivePage = new ActivePage { PageId = "w" } }));
        Assert.Equal("w", (await wifi.NextSentAsync()).ActivePage.PageId);
    }

    [Fact]
    public async Task WifiSetUpGoesOverBluetoothWithoutUsb()
    {
        var keys = new MemoryLinkKeyStore();
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var wifi = new WifiHost(keys, registry, Host, new NoServiceAdvertiser(), () => IPAddress.Loopback,
            new WifiServerOptions { BindAddress = IPAddress.Loopback, Ports = [0] }, TimeProvider.System, NullLinkLog.Instance);
        wifi.Start();
        var setup = new WifiSetup(registry, keys, wifi, Host, () => IPAddress.Parse("192.168.1.20"), NullLinkLog.Instance);

        var bt = new FakeBluetooth();
        bt.Pair("BluetoothLE#aa", "dp-a1b2c3d4e5f6");
        await using var manager = new BluetoothLinkManager(bt, registry, Host, new FakeTimeProvider(), NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => registry.Decks.Count == 1);
        Assert.True(WifiSetup.CanSetUp(registry.Decks[0]));

        Assert.Equal(WifiSetupResult.Sent, await setup.ConnectAsync("dp-a1b2c3d4e5f6", "Home", "secret123"));
        using var cts = new CancellationTokenSource(5000);
        Envelope config;
        do config = await bt.Latest("BluetoothLE#aa")!.Received.Reader.ReadAsync(cts.Token);
        while (config.BodyCase != Envelope.BodyOneofCase.WifiConfig);
        Assert.Equal("Home", config.WifiConfig.Ssid);
        Assert.Equal(keys.Get("dp-a1b2c3d4e5f6"), config.WifiConfig.LinkKey.ToByteArray());
    }
}
