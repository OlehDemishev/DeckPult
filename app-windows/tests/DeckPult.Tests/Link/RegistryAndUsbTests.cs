using System.Text;
using System.Threading.Channels;
using DeckPult.Core.Link;
using DeckPult.Core.Usb;
using DeckPult.Protocol;
using Google.Protobuf;
using static DeckPult.Tests.Link.TestData;

namespace DeckPult.Tests.Link;

public class DeckRegistryTests
{
    private static async Task<(HostSession Session, MemoryChannel Channel)> Connect(DeckRegistry registry, LinkKind kind,
        string deviceId = "dp-a1b2c3d4e5f6")
    {
        var channel = new MemoryChannel(kind, kind.ToString());
        var session = new HostSession(channel, Host, TimeProvider.System, NullLinkLog.Instance,
            kind == LinkKind.Wifi ? deviceId : null);
        registry.Track(session);
        session.Start();
        if (kind == LinkKind.Usb) await channel.NextSentAsync(); // opening ping
        channel.Deliver(Hello(deviceId));
        Assert.Equal(Envelope.BodyOneofCase.HelloAck, (await channel.NextSentAsync()).BodyCase);
        await Eventually(() => registry.Find(deviceId)?.HasLink(kind) == true);
        return (session, channel);
    }

    private static Envelope Page(string id) => new() { ActivePage = new ActivePage { PageId = id } };

    [Fact]
    public async Task OneDeckWithSeveralLinksIsShownOnceAndUsesTheBest()
    {
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var (wifiSession, wifi) = await Connect(registry, LinkKind.Wifi);
        Assert.Equal(LinkKind.Wifi, registry.Find("dp-a1b2c3d4e5f6")!.ActiveLink);
        var (usbSession, usb) = await Connect(registry, LinkKind.Usb);

        var deck = Assert.Single(registry.Decks);
        Assert.Equal(LinkKind.Usb, deck.ActiveLink);
        Assert.Equal([LinkKind.Usb, LinkKind.Wifi], deck.Links);

        Assert.Equal(SendResult.Sent, await registry.SendAsync(deck.DeviceId, Page("a")));
        Assert.Equal("a", (await usb.NextSentAsync()).ActivePage.PageId);
        Assert.Empty(wifi.DrainSent());

        // USB unplugged: the next message goes over Wi-Fi, the deck stays listed.
        usb.End();
        await usbSession.Completion.WaitAsync(TimeSpan.FromSeconds(5));
        await Eventually(() => registry.Find(deck.DeviceId)!.ActiveLink == LinkKind.Wifi);
        Assert.Equal(SendResult.Sent, await registry.SendAsync(deck.DeviceId, Page("b")));
        Assert.Equal("b", (await wifi.NextSentAsync()).ActivePage.PageId);

        wifi.End();
        await wifiSession.Completion.WaitAsync(TimeSpan.FromSeconds(5));
        await Eventually(() => registry.Decks.Count == 0);
        Assert.Equal(SendResult.Closed, await registry.SendAsync(deck.DeviceId, Page("c")));
    }

    [Fact]
    public async Task FallsBackWhenTheBestLinkIsClosedButNotYetRemoved()
    {
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var (_, wifi) = await Connect(registry, LinkKind.Wifi);
        var (usbSession, usb) = await Connect(registry, LinkKind.Usb);
        usb.FailWrites = true;
        // The failed write is not repeated on Wi-Fi: the deck may already have it.
        Assert.Equal(SendResult.Failed, await registry.SendAsync("dp-a1b2c3d4e5f6", Page("x")));
        Assert.Empty(wifi.DrainSent());
        await usbSession.Completion.WaitAsync(TimeSpan.FromSeconds(5));
        Assert.Equal(SendResult.Sent, await registry.SendAsync("dp-a1b2c3d4e5f6", Page("y")));
        Assert.Equal("y", (await wifi.NextSentAsync()).ActivePage.PageId);
    }

    [Fact]
    public async Task RestrictedSendSkipsWifi()
    {
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var (_, wifi) = await Connect(registry, LinkKind.Wifi);
        Assert.Equal(SendResult.Closed, await registry.SendAsync("dp-a1b2c3d4e5f6", Page("x"), [LinkKind.Usb, LinkKind.Bluetooth]));
        Assert.Empty(wifi.DrainSent());
    }

    [Fact]
    public async Task NewerLinkOfTheSameKindReplacesTheOlder()
    {
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var (first, _) = await Connect(registry, LinkKind.Wifi);
        var (second, _) = await Connect(registry, LinkKind.Wifi);
        Assert.Equal(CloseReason.Replaced, await first.Completion.WaitAsync(TimeSpan.FromSeconds(5)));
        Assert.True(second.IsEstablished);
        Assert.Single(registry.Decks);
    }

    /// <summary>Unplugged and plugged in again at once: the Hello of the old link can come after that of the new one.</summary>
    [Fact]
    public async Task OlderLinkSayingHelloLateDoesNotReplaceTheNewer()
    {
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var channel = new MemoryChannel(LinkKind.Usb, "old");
        var old = new HostSession(channel, Host, TimeProvider.System, NullLinkLog.Instance);
        registry.Track(old);
        old.Start();
        var (newer, _) = await Connect(registry, LinkKind.Usb);
        channel.Deliver(Hello("dp-a1b2c3d4e5f6"));
        Assert.Equal(CloseReason.Replaced, await old.Completion.WaitAsync(TimeSpan.FromSeconds(5)));
        Assert.False(newer.Completion.IsCompleted);
        Assert.Equal(newer.Token, Assert.Single(registry.Decks).ActiveToken);
    }

    [Fact]
    public async Task MessagesCarryDeviceAndLink()
    {
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var got = Channel.CreateUnbounded<DeckMessage>();
        registry.MessageReceived += m => got.Writer.TryWrite(m);
        var (_, usb) = await Connect(registry, LinkKind.Usb);
        usb.Deliver(KeyEvent(2));
        using var cts = new CancellationTokenSource(5000);
        var message = await got.Reader.ReadAsync(cts.Token);
        Assert.Equal(("dp-a1b2c3d4e5f6", LinkKind.Usb, "k3"), (message.DeviceId, message.Link, message.Envelope.KeyEvent.KeyId));
    }

    [Fact]
    public void DefaultNamesEndInTheLastFourDigitsOfTheId()
    {
        DeckSnapshot Deck(string id, string board) =>
            new(id, new Hello { DeviceId = id, BoardId = board }, LinkKind.Usb, [LinkKind.Usb], false);
        Assert.Equal("DeckPult 3F2A", DeckNames.Display(Deck("dp-0c1d2e4f3f2a", "es3c35p")));
        Assert.Equal("DeckPult DP-X", DeckNames.Display(Deck("dp-x", "")));
        Assert.Equal("Deck 3F2A", DeckNames.Default("dp-0c1d2e4f3f2a", "Deck {suffix}"));
    }
}

/// <summary>A deck that speaks the USB side of LINK.md over a byte stream.</summary>
internal sealed class FakeSerialDeck(Stream stream, string deviceId = "dp-a1b2c3d4e5f6")
{
    public readonly Channel<Envelope> Received = Channel.CreateUnbounded<Envelope>();
    public bool AnswerOpening { get; set; } = true;
    /// <summary>Hung deck: reads but answers nothing.</summary>
    public volatile bool Silent;
    private uint _seq;

    public async Task RunAsync(CancellationToken cancellationToken)
    {
        var decoder = new UsbFrameDecoder();
        var pending = new Queue<byte[]>();
        decoder.Envelope = pending.Enqueue;
        var buffer = new byte[256];
        await WriteAsync(Encoding.ASCII.GetBytes("ESP-ROM:esp32s3 boot log\r\n"));
        try
        {
            while (!cancellationToken.IsCancellationRequested)
            {
                var n = await stream.ReadAsync(buffer, cancellationToken);
                if (n == 0) return;
                decoder.Feed(buffer.AsSpan(0, n));
                while (pending.TryDequeue(out var bytes))
                {
                    var envelope = Envelope.Parser.ParseFrom(bytes);
                    Received.Writer.TryWrite(envelope);
                    if (Silent) continue;
                    if (envelope.Seq == 1 && AnswerOpening)
                    {
                        _seq = 0;
                        await SendAsync(Hello(deviceId, seq: 0));
                    }
                    else if (envelope.BodyCase == Envelope.BodyOneofCase.Ping && envelope.Seq != 1)
                    {
                        await SendAsync(new Envelope { Pong = new Pong { TimestampMs = envelope.Ping.TimestampMs } });
                    }
                }
            }
        }
        catch (OperationCanceledException)
        {
        }
        catch (IOException)
        {
        }
    }

    public async Task SendAsync(Envelope envelope)
    {
        envelope.Seq = ++_seq;
        await WriteAsync(UsbFrame.Encode(envelope.ToByteArray()));
    }

    public async Task WriteAsync(byte[] bytes) => await stream.WriteAsync(bytes);
}

public class SerialSessionTests
{
    [Fact]
    public async Task SessionOverInMemorySerialStream()
    {
        var (hostEnd, deckEnd) = DuplexStream.Create();
        var deck = new FakeSerialDeck(deckEnd);
        using var stop = new CancellationTokenSource();
        var deckTask = deck.RunAsync(stop.Token);

        var registry = new DeckRegistry(NullLinkLog.Instance);
        var channel = new SerialEnvelopeChannel(hostEnd, "COM-test", NullLinkLog.Instance);
        var logLines = Channel.CreateUnbounded<string>();
        channel.DeviceLog += line => logLines.Writer.TryWrite(line);
        var received = Channel.CreateUnbounded<DeckMessage>();
        registry.MessageReceived += m => received.Writer.TryWrite(m);
        var session = new HostSession(channel, Host, TimeProvider.System, NullLinkLog.Instance);
        registry.Track(session);
        session.Start();

        using var cts = new CancellationTokenSource(5000);
        var opening = await deck.Received.Reader.ReadAsync(cts.Token);
        Assert.Equal((1u, Envelope.BodyOneofCase.Ping), (opening.Seq, opening.BodyCase));
        var ack = await deck.Received.Reader.ReadAsync(cts.Token);
        Assert.Equal((2u, Envelope.BodyOneofCase.HelloAck), (ack.Seq, ack.BodyCase));
        await Eventually(() => registry.Decks.Count == 1);
        Assert.Equal("ESP-ROM:esp32s3 boot log", await logLines.Reader.ReadAsync(cts.Token));

        // Garbage and log text between frames do not disturb the session.
        await deck.WriteAsync([0x00, 0x05, 0x01, 0x00, 0xff, 0xfe, 0x00]);
        await deck.WriteAsync(Encoding.ASCII.GetBytes("I (1234) wifi: something\n"));
        await deck.SendAsync(KeyEvent(0));
        Assert.Equal("k3", (await received.Reader.ReadAsync(cts.Token)).Envelope.KeyEvent.KeyId);

        Assert.Equal(SendResult.Sent, await registry.SendAsync("dp-a1b2c3d4e5f6", new Envelope { ActivePage = new ActivePage { PageId = "p" } }));
        Assert.Equal("p", (await deck.Received.Reader.ReadAsync(cts.Token)).ActivePage.PageId);

        // Unplugged.
        deckEnd.Dispose();
        Assert.Equal(CloseReason.ChannelClosed, await session.Completion.WaitAsync(TimeSpan.FromSeconds(5)));
        await Eventually(() => registry.Decks.Count == 0);
        stop.Cancel();
        await deckTask;
    }
}

public class UsbLinkManagerTests
{
    private sealed class FakePorts : ISerialPortProvider
    {
        public readonly List<SerialPortInfo> Present = [];
        public readonly Dictionary<string, Func<Stream>> Openers = [];
        public readonly List<string> Opened = [];
        public event Action? PortsChanged;

        public IReadOnlyList<SerialPortInfo> GetPorts()
        {
            lock (Present) return Present.ToList();
        }

        public Task<Stream> OpenAsync(string portName, CancellationToken cancellationToken)
        {
            try
            {
                return Task.FromResult(Openers[portName]());
            }
            finally
            {
                lock (Opened) Opened.Add(portName); // after the attempt: tests change the opener once they see the count
            }
        }

        public void Changed() => PortsChanged?.Invoke();
        public int OpenCount(string port) { lock (Opened) return Opened.Count(p => p == port); }
    }

    private static SerialPortInfo Port(string name, int vid = 0x303A) => new(name, vid, 0x1001, $"USB\\VID_{vid:X4}&PID_1001\\{name}");

    [Fact]
    public async Task OpensOnlyEspressifPortsAndRetriesBusyOnes()
    {
        var time = new FakeTimeProvider();
        var ports = new FakePorts();
        ports.Present.Add(Port("COM3", vid: 0x10C4)); // someone else's USB-UART
        ports.Present.Add(Port("COM7"));
        var busy = true;
        Stream? deckEnd = null;
        ports.Openers["COM7"] = () =>
        {
            if (busy) throw new SerialPortBusyException("busy");
            var (host, deck) = DuplexStream.Create();
            Volatile.Write(ref deckEnd, deck);
            return host;
        };
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new UsbLinkManager(ports, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => ports.OpenCount("COM7") == 1);
        Assert.Equal(0, ports.OpenCount("COM3"));

        busy = false;
        await manager.RescanAsync();
        Assert.Equal(1, ports.OpenCount("COM7")); // not before 5 s
        time.Advance(TimeSpan.FromSeconds(5));
        await Eventually(() => Volatile.Read(ref deckEnd) is not null);
        await Eventually(() => ports.OpenCount("COM7") == 2);
        using var stop = new CancellationTokenSource();
        var deck = new FakeSerialDeck(deckEnd!);
        _ = deck.RunAsync(stop.Token);
        await Eventually(() => registry.Decks.Count == 1);
        stop.Cancel();
    }

    [Fact]
    public async Task PortWithoutHelloIsLeftAloneUntilUnplugged()
    {
        var time = new FakeTimeProvider();
        var ports = new FakePorts();
        ports.Present.Add(Port("COM9"));
        var deckEnds = new List<Stream>();
        ports.Openers["COM9"] = () =>
        {
            var (host, deck) = DuplexStream.Create();
            lock (deckEnds) deckEnds.Add(deck);
            return host;
        };
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new UsbLinkManager(ports, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => ports.OpenCount("COM9") == 1);
        for (var i = 0; i < 6; i++)
        {
            await Task.Delay(30);
            time.Advance(TimeSpan.FromSeconds(1));
        }
        await Eventually(() => manager.PortsLeftAlone.Contains("COM9"));
        time.Advance(TimeSpan.FromSeconds(20));
        await manager.RescanAsync();
        Assert.Equal(1, ports.OpenCount("COM9"));

        // Unplug and plug again: tried once more.
        lock (ports.Present) ports.Present.Clear();
        ports.Changed();
        await Eventually(() => manager.PortsLeftAlone.Count == 0);
        lock (ports.Present) ports.Present.Add(Port("COM9"));
        ports.Changed();
        await Eventually(() => ports.OpenCount("COM9") == 2);
    }

    [Fact]
    public async Task PortWhoseDeckFellSilentIsRetriedEveryFiveSeconds()
    {
        var time = new FakeTimeProvider();
        var ports = new FakePorts();
        ports.Present.Add(Port("COM5"));
        var decks = new List<FakeSerialDeck>();
        using var stop = new CancellationTokenSource();
        ports.Openers["COM5"] = () =>
        {
            var (host, deckEnd) = DuplexStream.Create();
            var deck = new FakeSerialDeck(deckEnd);
            lock (decks)
            {
                // The second time the deck hangs and answers nothing.
                deck.AnswerOpening = decks.Count == 0;
                decks.Add(deck);
            }
            _ = deck.RunAsync(stop.Token);
            return host;
        };
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new UsbLinkManager(ports, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => registry.Decks.Count == 1);
        // The deck hangs: silent for 15 s, then it gives no Hello on the reopened port either.
        lock (decks) decks[0].Silent = true;
        for (var i = 0; i < 40 && ports.OpenCount("COM5") < 3; i++)
        {
            await Task.Delay(20);
            time.Advance(TimeSpan.FromSeconds(1));
        }
        Assert.True(ports.OpenCount("COM5") >= 3, $"opened {ports.OpenCount("COM5")} times");
        Assert.Empty(manager.PortsLeftAlone);
    }

    [Fact]
    public async Task SuspendClosesAndResumeReopens()
    {
        var time = new FakeTimeProvider();
        var ports = new FakePorts();
        ports.Present.Add(Port("COM4"));
        var stop = new CancellationTokenSource();
        ports.Openers["COM4"] = () =>
        {
            var (host, deck) = DuplexStream.Create();
            _ = new FakeSerialDeck(deck).RunAsync(stop.Token);
            return host;
        };
        var registry = new DeckRegistry(NullLinkLog.Instance);
        await using var manager = new UsbLinkManager(ports, registry, Host, time, NullLinkLog.Instance);
        manager.Start();
        await Eventually(() => registry.Decks.Count == 1);
        await manager.SuspendAsync();
        await Eventually(() => registry.Decks.Count == 0);
        manager.Resume();
        await Eventually(() => registry.Decks.Count == 1);
        Assert.Equal(2, ports.OpenCount("COM4"));
        stop.Cancel();
    }
}
