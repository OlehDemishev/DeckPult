using DeckPult.Core.Link;
using DeckPult.Protocol;
using static DeckPult.Tests.Link.TestData;

namespace DeckPult.Tests.Link;

/// <summary>What the layout sync needs from the registry: the seq and link of a sent message, and the deck's acks.</summary>
public class TrackedSendTests
{
    private const string Id = "dp-a1b2c3d4e5f6";

    private static async Task<(HostSession Session, MemoryChannel Channel)> ConnectAsync(DeckRegistry registry, LinkKind kind,
        TimeProvider time)
    {
        var channel = new MemoryChannel(kind, kind.ToString());
        var session = new HostSession(channel, Host, time, NullLinkLog.Instance, kind == LinkKind.Wifi ? Id : null);
        registry.Track(session);
        session.Start();
        if (kind == LinkKind.Usb) await channel.NextSentAsync(); // opening ping
        channel.Deliver(Hello(Id));
        Assert.Equal(Envelope.BodyOneofCase.HelloAck, (await channel.NextSentAsync()).BodyCase);
        await Eventually(() => registry.Find(Id)?.HasLink(kind) == true);
        return (session, channel);
    }

    [Fact]
    public async Task SendTellsSeqAndLinkAndAcksFollowTheDecksMessages()
    {
        var time = new FakeTimeProvider();
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var events = new List<string>();
        registry.MessageReceived += m => { lock (events) events.Add($"msg {m.Envelope.BodyCase} {m.Token}"); };
        registry.AckReceived += a => { lock (events) events.Add($"ack {a.Ack} {a.Token}"); };
        var (_, usb) = await ConnectAsync(registry, LinkKind.Usb, time);
        var token = registry.Find(Id)!.ActiveToken;

        var sent = await registry.SendTrackedAsync(Id, new Envelope { LayoutCommit = new LayoutCommit { Revision = 1 } });
        Assert.Equal(SendResult.Sent, sent.Result);
        Assert.Equal(LinkKind.Usb, sent.Link);
        Assert.Equal(token, sent.Token);
        var written = await usb.NextSentAsync();
        Assert.Equal(written.Seq, sent.Seq);
        Assert.Equal(3u, sent.Seq); // opening Ping 1, HelloAck 2

        // LayoutState before the Pong, both acknowledging the commit: the message is raised before its ack.
        usb.Deliver(new Envelope { Seq = 2, Ack = sent.Seq, LayoutState = new LayoutState { Revision = 1 } });
        usb.Deliver(new Envelope { Seq = 3, Ack = sent.Seq + 1, Pong = new Pong() });
        await Eventually(() => { lock (events) return events.Count == 3; });
        lock (events)
            Assert.Equal([$"msg LayoutState {token}", $"ack {sent.Seq} {token}", $"ack {sent.Seq + 1} {token}"], events);
    }

    [Fact]
    public async Task SendOnOneLinkOnlyAndTokensChangeWhenTheDeckRestarts()
    {
        var time = new FakeTimeProvider();
        var registry = new DeckRegistry(NullLinkLog.Instance);
        var (_, wifi) = await ConnectAsync(registry, LinkKind.Wifi, time);
        var wifiToken = registry.Find(Id)!.ActiveToken;
        var (_, usb) = await ConnectAsync(registry, LinkKind.Usb, time);
        var usbToken = registry.Find(Id)!.ActiveToken;
        Assert.NotEqual(wifiToken, usbToken);

        var onWifi = await registry.SendTrackedAsync(Id, new Envelope { Ping = new Ping() }, wifiToken);
        Assert.Equal((SendResult.Sent, LinkKind.Wifi), (onWifi.Result, onWifi.Link));
        Assert.Equal(Envelope.BodyOneofCase.Ping, (await wifi.NextSentAsync()).BodyCase);
        Assert.Empty(usb.DrainSent());

        var gone = await registry.SendTrackedAsync(Id, new Envelope { Ping = new Ping() }, new LinkToken(-1, 0));
        Assert.Equal(SendResult.Closed, gone.Result);

        // The deck restarts its session on Wi-Fi: same link, new token, acks count from 0 again.
        var acks = new List<DeckAck>();
        registry.AckReceived += a => { lock (acks) acks.Add(a); };
        wifi.Deliver(Hello(Id, seq: 1, transport: Transport.Wifi));
        Assert.Equal(Envelope.BodyOneofCase.HelloAck, (await wifi.NextSentAsync()).BodyCase);
        await Eventually(() => registry.Decks.Single().ActiveToken == usbToken);
        var stale = await registry.SendTrackedAsync(Id, new Envelope { Ping = new Ping() }, wifiToken);
        Assert.Equal(SendResult.Closed, stale.Result);
        wifi.Deliver(new Envelope { Seq = 2, Ack = 1, Pong = new Pong() });
        await Eventually(() => { lock (acks) return acks.Count == 1; });
        lock (acks)
        {
            Assert.NotEqual(wifiToken, acks[0].Token);
            Assert.Equal(wifiToken.Session, acks[0].Token.Session);
            Assert.Equal(1u, acks[0].Ack);
        }
    }

    [Fact]
    public void SessionCoreTracksAcksPerSession()
    {
        var core = new SessionCore(LinkKind.Wifi, Host);
        var now = DateTimeOffset.UnixEpoch;
        core.Start(now);
        core.Receive(Hello(Id, transport: Transport.Wifi), now);
        Assert.True(core.TrySend(new Envelope { ActivePage = new ActivePage() }, out var seq));
        Assert.Equal(2u, seq);
        core.Receive(new Envelope { Seq = 2, Ack = 2, Pong = new Pong() }, now);
        Assert.Equal(2u, core.LastReceivedAck);
        core.Receive(new Envelope { Seq = 3, Ack = 1, Pong = new Pong() }, now); // never goes back
        Assert.Equal(2u, core.LastReceivedAck);
        core.Receive(Hello(Id, seq: 1, transport: Transport.Wifi), now);
        Assert.Equal(0u, core.LastReceivedAck);
    }
}
