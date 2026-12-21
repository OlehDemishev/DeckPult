using DeckPult.Core.Link;
using DeckPult.Protocol;
using static DeckPult.Tests.Link.TestData;

namespace DeckPult.Tests.Link;

/// <summary>The pure session (LINK.md, "Session" and USB "Opening") with explicit times.</summary>
public class SessionCoreTests
{
    private static readonly DateTimeOffset T0 = new(2026, 12, 17, 10, 0, 0, TimeSpan.Zero);
    private static DateTimeOffset At(double seconds) => T0.AddSeconds(seconds);

    private static List<Envelope> Drain(SessionCore core)
    {
        var list = new List<Envelope>();
        while (core.DequeueOutgoing() is { } e) list.Add(e);
        return list;
    }

    private static SessionCore OpenUsb()
    {
        var core = new SessionCore(LinkKind.Usb, Host);
        core.Start(T0);
        Drain(core);
        core.Receive(Hello(), At(0.2));
        Drain(core);
        return core;
    }

    [Fact]
    public void UsbOpensWithPingSeq1EverySecondUntilHello()
    {
        var core = new SessionCore(LinkKind.Usb, Host);
        core.Start(T0);
        var first = Assert.Single(Drain(core));
        Assert.Equal(Envelope.BodyOneofCase.Ping, first.BodyCase);
        Assert.Equal(1u, first.Seq);
        Assert.Equal(At(1), core.NextDeadline(T0));

        core.Tick(At(0.5));
        Assert.Empty(Drain(core));
        core.Tick(At(1));
        var second = Assert.Single(Drain(core));
        Assert.Equal(1u, second.Seq);
        Assert.Equal(Envelope.BodyOneofCase.Ping, second.BodyCase);
    }

    [Fact]
    public void UsbGivesUpAfterFiveSecondsWithoutHello()
    {
        var core = new SessionCore(LinkKind.Usb, Host);
        core.Start(T0);
        for (var s = 1; s < 5; s++) core.Tick(At(s));
        Assert.Equal(SessionState.Opening, core.State);
        // Log text or a stale deck's Pong does not count as Hello.
        core.Receive(new Envelope { Seq = 9, Pong = new Pong() }, At(4.5));
        core.Tick(At(5));
        Assert.Equal(SessionState.Closed, core.State);
        Assert.Equal(CloseReason.NoHello, core.CloseReason);
    }

    [Fact]
    public void HelloGetsHelloAckWithSeq2OnUsb()
    {
        var core = new SessionCore(LinkKind.Usb, Host);
        core.Start(T0);
        Drain(core);
        core.Receive(Hello(seq: 1), At(0.3));
        var ack = Assert.Single(Drain(core));
        Assert.Equal(Envelope.BodyOneofCase.HelloAck, ack.BodyCase);
        Assert.Equal(2u, ack.Seq);
        Assert.Equal(1u, ack.Ack);
        Assert.Equal(Host.HostId, ack.HelloAck.HostId);
        Assert.Equal(1u, ack.HelloAck.ProtocolVersion);
        Assert.False(ack.HelloAck.FirmwareUpdateAvailable);
        Assert.Equal(SessionState.Established, core.State);
    }

    [Fact]
    public void WifiHelloAckHasSeq1AndChecksDeviceId()
    {
        var core = new SessionCore(LinkKind.Wifi, Host, "dp-a1b2c3d4e5f6");
        core.Start(T0);
        Assert.Empty(Drain(core));
        core.Receive(Hello(), T0);
        Assert.Equal(1u, Assert.Single(Drain(core)).Seq);

        var other = new SessionCore(LinkKind.Wifi, Host, "dp-a1b2c3d4e5f6");
        other.Start(T0);
        other.Receive(Hello("dp-ffffffffffff"), T0);
        Assert.Equal(CloseReason.Protocol, other.CloseReason);
    }

    [Fact]
    public void HelloAckFieldsFitTheDecksFieldSizes()
    {
        var host = new HostIdentity(Host.HostId, new string('ü', 40) + "😀", "0.1.0-preview.12345+build.abcdef");
        var core = new SessionCore(LinkKind.Usb, host);
        core.Start(T0);
        Drain(core);
        core.Receive(Hello(), At(0.1));
        var ack = Assert.Single(Drain(core)).HelloAck;
        Assert.Equal(new string('ü', 31), ack.HostName);                 // 62 bytes: a 32nd 'ü' would make 64
        Assert.Equal("0.1.0-preview.12345+bui", ack.AppVersion);          // 23 bytes
        Assert.Equal("Mac mini – Büro", Utf8Text.Truncate("Mac mini – Büro", 63));
        Assert.Equal("ab", Utf8Text.Truncate("ab😀", 5));                 // never half a surrogate pair
        Assert.Equal("ab😀", Utf8Text.Truncate("ab😀", 6));
    }

    [Fact]
    public void OnlySessionMessagesBeforeHello()
    {
        var core = new SessionCore(LinkKind.Usb, Host);
        core.Start(T0);
        Drain(core);
        core.Receive(KeyEvent(2), At(0.1));
        Assert.Null(core.DequeueDelivered());
        Assert.False(core.TrySend(new Envelope { ActivePage = new ActivePage { PageId = "main" } }));
    }

    [Fact]
    public void PingsEveryFiveSecondsAndAnswersPings()
    {
        var core = OpenUsb();
        core.Tick(At(5.2));
        var ping = Assert.Single(Drain(core));
        Assert.Equal(Envelope.BodyOneofCase.Ping, ping.BodyCase);
        Assert.Equal(3u, ping.Seq);
        Assert.Equal((ulong)At(5.2).ToUnixTimeMilliseconds(), ping.Ping.TimestampMs);
        core.Tick(At(7));
        Assert.Empty(Drain(core));

        core.Receive(new Envelope { Seq = 2, Ping = new Ping { TimestampMs = 1234 } }, At(8));
        var pong = Assert.Single(Drain(core));
        Assert.Equal(1234ul, pong.Pong.TimestampMs);
        Assert.Equal(2u, pong.Ack);
    }

    [Fact]
    public void DropsLinkAfterFifteenSecondsOfSilence()
    {
        var core = OpenUsb();
        core.Receive(new Envelope { Seq = 2, Pong = new Pong() }, At(10));
        core.Tick(At(24.9));
        Assert.Equal(SessionState.Established, core.State);
        core.Tick(At(25));
        Assert.Equal(CloseReason.Silence, core.CloseReason);
    }

    [Fact]
    public void OnlyDecodableEnvelopesKeepTheLinkAlive()
    {
        var core = OpenUsb();
        core.Receive([0xff, 0xff, 0xff], At(10));                 // undecodable: not activity
        core.Tick(At(15.3));
        Assert.Equal(CloseReason.Silence, core.CloseReason);

        var other = OpenUsb();
        other.Receive(new Envelope { Seq = 5 }, At(10));          // decodable, even without a known body: activity
        other.Tick(At(15.3));
        Assert.Equal(SessionState.Established, other.State);
        other.Tick(At(25));
        Assert.Equal(CloseReason.Silence, other.CloseReason);
    }

    [Theory]
    [InlineData("")]
    [InlineData("dp-\n")]
    [InlineData("dp-A1B2C3D4E5F6")]
    [InlineData("dp-a1b2c3d4e5f")]
    [InlineData("dp-a1b2c3d4e5f60")]
    [InlineData("vd-a1b2c3d4e5f6")]
    [InlineData("dp-a1b2c3d4e5g6")]
    public void MalformedDeviceIdGetsErrorAndNoHelloAck(string deviceId)
    {
        var core = new SessionCore(LinkKind.Usb, Host);
        core.Start(T0);
        Drain(core);
        core.Receive(Hello(deviceId, seq: 1), At(0.1));
        var error = Assert.Single(Drain(core));
        Assert.Equal(Envelope.BodyOneofCase.Error, error.BodyCase);
        Assert.Equal(ErrorCode.UnexpectedMessage, error.Error.Code);
        Assert.Equal(1u, error.Error.InReplyTo);
        Assert.Equal(SessionState.Opening, core.State);
    }

    [Fact]
    public void DeliversAppMessagesAndSetsSeqAndAck()
    {
        var core = OpenUsb();
        core.Receive(KeyEvent(7), At(1));
        Assert.Equal(Envelope.BodyOneofCase.KeyEvent, core.DequeueDelivered()!.BodyCase);
        Assert.True(core.TrySend(new Envelope { ActivePage = new ActivePage { PageId = "p2" } }));
        var sent = Assert.Single(Drain(core));
        Assert.Equal(3u, sent.Seq);
        Assert.Equal(7u, sent.Ack);
    }

    [Fact]
    public void VersionMismatchKeepsOnlySessionMessages()
    {
        var core = new SessionCore(LinkKind.Usb, Host);
        core.Start(T0);
        Drain(core);
        core.Receive(Hello(protocol: 0), At(0.1));
        var ack = Assert.Single(Drain(core));
        Assert.True(ack.HelloAck.FirmwareUpdateAvailable);
        Assert.True(core.VersionMismatch);
        core.Receive(KeyEvent(2), At(1));
        Assert.Null(core.DequeueDelivered());
        Assert.False(core.TrySend(new Envelope { ActivePage = new ActivePage() }));
        core.Receive(new Envelope { Seq = 3, Ping = new Ping { TimestampMs = 5 } }, At(2));
        Assert.Equal(Envelope.BodyOneofCase.Pong, Assert.Single(Drain(core)).BodyCase);
    }

    [Fact]
    public void SecondHelloRestartsAndAnotherDeviceClosesTheLink()
    {
        var core = OpenUsb();
        core.Receive(Hello(seq: 1), At(3));
        Assert.Equal(Envelope.BodyOneofCase.HelloAck, Assert.Single(Drain(core)).BodyCase);
        Assert.Equal(1, core.Restarts);
        core.Receive(Hello("dp-000000000001"), At(4));
        Assert.Equal(CloseReason.Protocol, core.CloseReason);
    }
}

/// <summary>The session driver with a fake <see cref="TimeProvider"/>.</summary>
public class HostSessionTimingTests
{
    /// <summary>Lets the session loop finish the work in hand (and re-arm its timer) before the clock moves.</summary>
    private static Task Settle() => Task.Delay(50);

    [Fact]
    public async Task UsbOpeningPingsThenGivesUp()
    {
        var time = new FakeTimeProvider();
        var channel = new MemoryChannel(LinkKind.Usb);
        var session = new HostSession(channel, Host, time, NullLinkLog.Instance);
        session.Start();
        Assert.Equal(1u, (await channel.NextSentAsync()).Seq);
        for (var i = 0; i < 4; i++)
        {
            await Settle();
            time.Advance(TimeSpan.FromSeconds(1));
            Assert.Equal(Envelope.BodyOneofCase.Ping, (await channel.NextSentAsync()).BodyCase);
        }
        await Settle();
        time.Advance(TimeSpan.FromSeconds(1));
        Assert.Equal(CloseReason.NoHello, await session.Completion.WaitAsync(TimeSpan.FromSeconds(5)));
        Assert.True(channel.Disposed);
    }

    [Fact]
    public async Task EstablishedSessionPingsAndTimesOut()
    {
        var time = new FakeTimeProvider();
        var channel = new MemoryChannel(LinkKind.Usb);
        var session = new HostSession(channel, Host, time, NullLinkLog.Instance);
        var established = new TaskCompletionSource();
        session.Established += _ => established.TrySetResult();
        session.Start();
        await channel.NextSentAsync();
        channel.Deliver(Hello());
        Assert.Equal(Envelope.BodyOneofCase.HelloAck, (await channel.NextSentAsync()).BodyCase);
        await established.Task.WaitAsync(TimeSpan.FromSeconds(5));
        Assert.True(session.IsEstablished);
        Assert.Equal("dp-a1b2c3d4e5f6", session.DeviceId);

        await Settle();
        time.Advance(TimeSpan.FromSeconds(5));
        Assert.Equal(Envelope.BodyOneofCase.Ping, (await channel.NextSentAsync()).BodyCase);
        await Settle();
        time.Advance(TimeSpan.FromSeconds(5));
        Assert.Equal(Envelope.BodyOneofCase.Ping, (await channel.NextSentAsync()).BodyCase);
        await Settle();
        time.Advance(TimeSpan.FromSeconds(5));
        Assert.Equal(CloseReason.Silence, await session.Completion.WaitAsync(TimeSpan.FromSeconds(5)));
    }

    [Fact]
    public async Task SendAndReceiveAfterHandshake()
    {
        var time = new FakeTimeProvider();
        var channel = new MemoryChannel(LinkKind.Wifi);
        var session = new HostSession(channel, Host, time, NullLinkLog.Instance, "dp-a1b2c3d4e5f6");
        var received = new TaskCompletionSource<Envelope>();
        session.MessageReceived += (_, e) => received.TrySetResult(e);
        Assert.Equal(SendResult.NotReady, await session.SendAsync(new Envelope { ActivePage = new ActivePage() }));
        session.Start();
        Assert.Equal(SendResult.NotReady, await session.SendAsync(new Envelope { ActivePage = new ActivePage() }));
        channel.Deliver(Hello(transport: Transport.Wifi));
        Assert.Equal(1u, (await channel.NextSentAsync()).Seq);
        Assert.Equal(SendResult.Sent, await session.SendAsync(new Envelope { ActivePage = new ActivePage { PageId = "x" } }));
        Assert.Equal("x", (await channel.NextSentAsync()).ActivePage.PageId);
        channel.Deliver(KeyEvent(2));
        Assert.Equal("k3", (await received.Task.WaitAsync(TimeSpan.FromSeconds(5))).KeyEvent.KeyId);

        channel.End();
        Assert.Equal(CloseReason.ChannelClosed, await session.Completion.WaitAsync(TimeSpan.FromSeconds(5)));
        Assert.Equal(SendResult.Closed, await session.SendAsync(new Envelope { ActivePage = new ActivePage() }));
    }

    [Fact]
    public async Task WriteFailureClosesTheSession()
    {
        var time = new FakeTimeProvider();
        var channel = new MemoryChannel(LinkKind.Usb) { FailWrites = true };
        var session = new HostSession(channel, Host, time, NullLinkLog.Instance);
        session.Start();
        Assert.Equal(CloseReason.ChannelClosed, await session.Completion.WaitAsync(TimeSpan.FromSeconds(5)));
    }
}
