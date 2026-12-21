using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using static DeckPult.Tests.Layouts.Samples;
using Kind = DeckPult.Protocol.Envelope.BodyOneofCase;

namespace DeckPult.Tests.Layouts;

/// <summary>Send, icons, pull, failures and retries, conflicts (docs/EDITOR.md; LINK.md rule 7).</summary>
public class SyncTransferTests
{
    private const string Id = "dp-a1b2c3d4e5f6";

    private static async Task<SyncHarness> SyncedDeckAsync(FakeDeck? deck = null, LayoutDocument? layout = null)
    {
        deck ??= new FakeDeck();
        layout ??= Layout(revision: 3);
        Install(deck, layout.LayoutId, layout.Revision);
        deck.Pages = layout.Pages.Select(p => p.Clone()).ToList();
        var h = await SyncHarness.StartAsync(deck, Record(Id, layout, synced: layout.Revision));
        await h.ConnectAsync();
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        return h;
    }

    private static async Task EditAndSendAsync(SyncHarness h, string label, params string[] icons)
    {
        await h.Sync.SaveLayoutAsync(Id, Layout(label: label, icons: icons).ToJson());
        await h.Sync.SendLayoutAsync(Id);
        await h.SettleAsync();
    }

    [Fact]
    public async Task TheRotationIsSentWithTheLayout()
    {
        await using var h = await SyncedDeckAsync();
        var layout = Layout();
        await h.Sync.SaveLayoutAsync(Id, new LayoutDocument(layout.LayoutId, layout.Revision, layout.StartPageId, layout.Pages, 180).ToJson());
        await h.Sync.SendLayoutAsync(Id);
        await h.SettleAsync();
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Equal(180u, h.Deck.Rotation);
    }

    [Fact]
    public async Task EveryMessageIsConfirmedBeforeTheNext()
    {
        await using var h = await SyncedDeckAsync();
        h.Deck.Hold = true;
        await EditAndSendAsync(h, "Next");

        var expected = new List<Kind>();
        foreach (var message in new[] { Kind.LayoutBegin, Kind.LayoutPage, Kind.LayoutPage, Kind.LayoutCommit })
        {
            expected.AddRange([message, Kind.Ping]);
            Assert.Equal(expected, h.ReceivedKinds()); // nothing more until the deck acknowledged the Ping
            Assert.Equal(SyncState.Sending, (await h.SyncAsync()).State);
            h.Deck.Release(keepHolding: true);
            await h.SettleAsync();
        }
        Assert.Equal(expected, h.ReceivedKinds());
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Equal(4u, h.Deck.Revision);
        var progress = h.SyncEvents.Where(e => e.Sync.State == SyncState.Sending).Select(e => e.Sync.Progress!.Value).ToList();
        Assert.Equal(progress.Order(), progress);
        Assert.True(progress.Count >= 3);
    }

    [Fact]
    public async Task RefusedSendFailsAndIsRetriedOnlyAfterAReconnect()
    {
        await using var h = await SyncedDeckAsync();
        h.Deck.Reject = e => e.BodyCase == Kind.LayoutPage ? ErrorCode.BadLayout : null;
        await EditAndSendAsync(h, "Next");

        Assert.Equal(new SyncInfo(SyncState.Failed, null, SyncError.Rejected), await h.SyncAsync());
        Assert.True(h.Stored()!.SendRequested);
        Assert.Equal(3u, h.Deck.Revision);
        var sent = h.Deck.Received.Count;

        // Another LayoutState on the same link: no new attempt (not in a loop).
        h.Deck.AnnounceState();
        await h.SettleAsync();
        Assert.Equal(sent, h.Deck.Received.Count);
        Assert.Equal(SyncState.Failed, (await h.SyncAsync()).State);

        // Saving never retries it either.
        await h.Sync.SaveLayoutAsync(Id, Layout(label: "Later").ToJson());
        await h.SettleAsync();
        Assert.Equal(sent, h.Deck.Received.Count);
        Assert.Equal(SyncState.Failed, (await h.SyncAsync()).State);

        h.Deck.Reject = null;
        await h.DisconnectAsync();
        Assert.Equal(new SyncInfo(SyncState.Failed, null, SyncError.Rejected), await h.SyncAsync());
        await h.ConnectAsync();
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Equal("Later", h.Deck.Pages[0].Tiles[0].Label);
        Assert.False(h.Stored()!.SendRequested);
    }

    [Fact]
    public async Task UserSendRetriesOnTheSameLink()
    {
        await using var h = await SyncedDeckAsync();
        h.Deck.Reject = e => e.BodyCase == Kind.LayoutCommit ? ErrorCode.StorageFull : null;
        await EditAndSendAsync(h, "Next");
        Assert.Equal(new SyncInfo(SyncState.Failed, null, SyncError.StorageFull), await h.SyncAsync());

        h.Deck.Reject = null;
        await h.Sync.SendLayoutAsync(Id);
        await h.SettleAsync();
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
    }

    [Fact]
    public async Task CommitConfirmedWithoutLayoutStateIsRejected()
    {
        await using var h = await SyncedDeckAsync();
        h.Deck.SilentCommit = true;
        await EditAndSendAsync(h, "Next");
        Assert.Equal(new SyncInfo(SyncState.Failed, null, SyncError.Rejected), await h.SyncAsync());
    }

    [Fact]
    public async Task LostLinkFailsTheSendWhichFinishesAfterTheReconnect()
    {
        await using var h = await SyncedDeckAsync();
        h.Deck.Hold = true;
        await EditAndSendAsync(h, "Next");
        h.Deck.Release(keepHolding: true);
        await h.SettleAsync();
        await h.DisconnectAsync();

        Assert.Equal(new SyncInfo(SyncState.Failed, null, SyncError.Link), await h.SyncAsync());
        Assert.Equal(3u, h.Deck.Revision);
        Assert.True(h.Stored()!.SendRequested);

        h.Deck.Hold = false;
        await h.ConnectAsync();
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Equal(4u, h.Deck.Revision);
    }

    [Fact]
    public async Task BestLinkChangingMidTransferRestartsOnTheNewLink()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutA, 3);
        await using var h = await SyncHarness.StartAsync(deck, Record(Id, Layout(revision: 3), synced: 3));
        await h.ConnectAsync(LinkKind.Wifi);
        h.Deck.Hold = true;
        await EditAndSendAsync(h, "Next");
        Assert.Equal([LinkKind.Wifi, LinkKind.Wifi], h.Deck.ReceivedOn);

        h.Deck.Hold = false;
        await h.ConnectAsync(LinkKind.Usb); // USB is better: the Wi-Fi transfer fails, the next LayoutState (on USB) restarts it

        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Equal(4u, h.Deck.Revision);
        Assert.All(h.Deck.ReceivedOn.Skip(2), link => Assert.Equal(LinkKind.Usb, link));
        Assert.Equal(1, h.Deck.Received.Count(e => e.BodyCase == Kind.LayoutCommit));
    }

    [Fact]
    public async Task UnansweredConfirmationTimesOut()
    {
        await using var h = await SyncedDeckAsync();
        h.Deck.Drop = e => e.BodyCase == Kind.Ping;
        await EditAndSendAsync(h, "Next");
        Assert.Equal(SyncState.Sending, (await h.SyncAsync()).State);

        h.Time.Advance(LayoutSync.AnswerTimeout - TimeSpan.FromMilliseconds(1));
        await h.SettleAsync();
        Assert.Equal(SyncState.Sending, (await h.SyncAsync()).State);
        h.Time.Advance(TimeSpan.FromMilliseconds(1));
        await h.SettleAsync();
        Assert.Equal(new SyncInfo(SyncState.Failed, null, SyncError.Timeout), await h.SyncAsync());
    }

    [Fact]
    public async Task EditsSavedDuringASendStayEdited()
    {
        await using var h = await SyncedDeckAsync();
        h.Deck.Hold = true;
        await EditAndSendAsync(h, "Sent");
        await h.Sync.SaveLayoutAsync(Id, Layout(label: "Edited meanwhile").ToJson());
        h.Deck.Release();
        await h.SettleAsync();

        Assert.Equal("Sent", h.Deck.Pages[0].Tiles[0].Label);
        var stored = h.Stored()!;
        Assert.Equal(4u, stored.SyncedRevision);
        Assert.Equal(4u, stored.Layout!.Revision);
        Assert.True(stored.Edited);
        Assert.False(stored.SendRequested);
        Assert.Equal("Edited meanwhile", stored.Layout.Pages[0].Tiles[0].Label);
        Assert.Equal(new SyncInfo(SyncState.Draft), await h.SyncAsync());
    }

    [Fact]
    public async Task SendAskedForDuringASendFollowsIt()
    {
        await using var h = await SyncedDeckAsync();
        h.Deck.Hold = true;
        await EditAndSendAsync(h, "First");
        await EditAndSendAsync(h, "Second"); // one transfer at a time: this one waits
        Assert.Single(h.Deck.Received, e => e.BodyCase == Kind.LayoutBegin);
        h.Deck.Release();
        await h.SettleAsync();

        Assert.Equal("Second", h.Deck.Pages[0].Tiles[0].Label);
        Assert.Equal(5u, h.Deck.Revision);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Equal(2, h.Deck.Received.Count(e => e.BodyCase == Kind.LayoutCommit));
    }

    [Fact]
    public async Task SendWhileDisconnectedIsPendingAndGoesOutOnConnect()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutA, 3);
        await using var h = await SyncHarness.StartAsync(deck, Record(Id, Layout(revision: 3), synced: 3));
        await h.Sync.SaveLayoutAsync(Id, Layout(label: "Offline").ToJson());
        await h.Sync.SendLayoutAsync(Id);
        await h.SettleAsync();
        Assert.Equal(new SyncInfo(SyncState.Pending), await h.SyncAsync());

        await h.ConnectAsync();
        Assert.Equal("Offline", h.Deck.Pages[0].Tiles[0].Label);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
    }

    // ---- icons ----

    [Fact]
    public async Task MissingIconsAreUploadedInConfirmedChunksAfterTheCommit()
    {
        var (bigId, bigData) = BigIcon;
        var (smallId, smallData) = SmallIcon;
        await using var h = await SyncedDeckAsync();
        h.Store.PutIcon(bigData);
        h.Store.PutIcon(smallData);
        await EditAndSendAsync(h, "Icons", bigId, smallId);

        Assert.Equal(bigData, h.Deck.Icons[bigId]);
        Assert.Equal(smallData, h.Deck.Icons[smallId]);
        var chunks = h.Deck.Received.Where(e => e.BodyCase == Kind.IconChunk).Select(e => e.IconChunk).ToList();
        Assert.All(chunks, c => Assert.InRange(c.Data.Length, 1, IconFile.ChunkBytes));
        Assert.Equal((bigData.Length + IconFile.ChunkBytes - 1) / IconFile.ChunkBytes + 1, chunks.Count);
        // Every chunk is followed by a Ping.
        var kinds = h.ReceivedKinds();
        for (var i = 0; i < kinds.Count; i++)
            if (kinds[i] == Kind.IconChunk) Assert.Equal(Kind.Ping, kinds[i + 1]);
        Assert.True(kinds.IndexOf(Kind.IconChunk) > kinds.IndexOf(Kind.LayoutCommit));
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        // Icon uploads do not change the state: synced right after the commit, nothing after it.
        var states = h.SyncEvents.Select(e => e.Sync.State).ToList();
        Assert.Equal(SyncState.Synced, states[^1]);
        Assert.Equal(states.Count - 1, states.IndexOf(SyncState.Synced, states.LastIndexOf(SyncState.Sending)));
    }

    [Fact]
    public async Task InterruptedIconUploadFinishesAfterTheReconnect()
    {
        var (bigId, bigData) = BigIcon;
        await using var h = await SyncedDeckAsync();
        h.Store.PutIcon(bigData);
        var chunksSeen = 0;
        h.Deck.Drop = e => e.BodyCase == Kind.IconChunk && ++chunksSeen >= 2;
        await EditAndSendAsync(h, "Icons", bigId);
        Assert.False(h.Deck.Icons.ContainsKey(bigId));
        // Every chunk was confirmed, yet the deck still lists the icon: not uploaded again on this link (no loop).
        var chunks = h.Deck.Received.Count(e => e.BodyCase == Kind.IconChunk);
        Assert.Equal((bigData.Length + IconFile.ChunkBytes - 1) / IconFile.ChunkBytes, chunks);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());

        await h.DisconnectAsync();
        h.Deck.Drop = null;
        await h.ConnectAsync();
        Assert.Equal(bigData, h.Deck.Icons[bigId]);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Single(h.Deck.Received, e => e.BodyCase == Kind.LayoutBegin); // the layout itself is not sent again
    }

    [Fact]
    public async Task RefusedIconIsNotRetriedOnThisLink()
    {
        var (bigId, bigData) = BigIcon;
        var (smallId, smallData) = SmallIcon;
        await using var h = await SyncedDeckAsync();
        h.Store.PutIcon(bigData);
        h.Store.PutIcon(smallData);
        h.Deck.Reject = e => e.BodyCase == Kind.IconChunk && e.IconChunk.IconId == bigId ? ErrorCode.BadIconChunk : null;
        await EditAndSendAsync(h, "Icons", bigId, smallId);

        Assert.Equal(smallData, h.Deck.Icons[smallId]);
        Assert.False(h.Deck.Icons.ContainsKey(bigId));
        Assert.Single(h.Deck.Received, e => e.BodyCase == Kind.IconChunk && e.IconChunk.IconId == bigId);
        h.Deck.AnnounceState();
        await h.SettleAsync();
        Assert.Single(h.Deck.Received, e => e.BodyCase == Kind.IconChunk && e.IconChunk.IconId == bigId);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync()); // a missing icon is not an error for the user's work

        h.Deck.Reject = null;
        await h.DisconnectAsync();
        await h.ConnectAsync();
        Assert.Equal(bigData, h.Deck.Icons[bigId]);
    }

    [Fact]
    public async Task FullDeckReportsStorageFull()
    {
        var (bigId, bigData) = BigIcon;
        await using var h = await SyncedDeckAsync();
        h.Deck.IconSpace = 100;
        h.Store.PutIcon(bigData);
        await EditAndSendAsync(h, "Icons", bigId);
        Assert.Equal(new SyncInfo(SyncState.Synced, null, SyncError.StorageFull), await h.SyncAsync());
    }

    [Fact]
    public async Task IconTheAppDoesNotHaveIsLeftMissing()
    {
        await using var h = await SyncedDeckAsync();
        await EditAndSendAsync(h, "Icons", "i-00000000000000000000");
        Assert.DoesNotContain(Kind.IconChunk, h.ReceivedKinds());
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
    }

    // ---- pull ----

    [Fact]
    public async Task PullReadsPagesThenTheIconsTheAppLacks()
    {
        var (bigId, bigData) = BigIcon;
        var (smallId, smallData) = SmallIcon;
        var deck = new FakeDeck();
        Install(deck, LayoutB, 6, "Deck", bigId, smallId, "i-11111111111111111111");
        deck.Icons[bigId] = bigData;
        deck.Icons[smallId] = smallData;
        await using var h = await SyncHarness.StartAsync(deck);
        h.Store.PutIcon(smallData); // already here: not read again
        await h.ConnectAsync();

        Assert.Equal(bigData, h.Store.ReadIcon(bigId));
        var requests = h.Deck.Received.Where(e => e.BodyCase == Kind.IconRequest).Select(e => e.IconRequest).ToList();
        Assert.All(requests, r => Assert.Equal(bigId, r.IconId)); // the missing one (listed by the deck) is not asked for
        Assert.Equal(Enumerable.Range(0, requests.Count).Select(i => (uint)(i * IconFile.ChunkBytes)), requests.Select(r => r.Offset));
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
    }

    [Fact]
    public async Task PullRestartsAfterBadLayoutFromTheNextLayoutState()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutB, 6);
        var refused = false;
        deck.Reject = e => e.BodyCase == Kind.LayoutPageRequest && e.LayoutPageRequest.Index == 1 && !refused && (refused = true)
            ? ErrorCode.BadLayout : null;
        await using var h = await SyncHarness.StartAsync(deck);
        await h.ConnectAsync();
        Assert.Null(await h.LayoutAsync());

        Install(h.Deck, LayoutB, 7, "Changed");
        h.Deck.AnnounceState();
        await h.SettleAsync();
        var layout = (await h.LayoutAsync())!;
        Assert.Equal(7u, layout.Revision);
        Assert.Equal("Changed", layout.Pages[0].Tiles[0].Label);
    }

    [Fact]
    public async Task UnansweredPullFailsAfterFifteenSeconds()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutB, 6);
        deck.Drop = e => e.BodyCase == Kind.LayoutPageRequest;
        await using var h = await SyncHarness.StartAsync(deck);
        await h.ConnectAsync();
        Assert.Equal(SyncState.Pulling, (await h.SyncAsync()).State);

        h.Time.Advance(LayoutSync.AnswerTimeout);
        await h.SettleAsync();
        Assert.Equal(new SyncInfo(SyncState.Failed, null, SyncError.Timeout), await h.SyncAsync());
        Assert.Null(await h.LayoutAsync());

        h.Deck.Drop = null;
        h.Deck.AnnounceState(); // same link: no loop
        await h.SettleAsync();
        Assert.Equal(SyncState.Failed, (await h.SyncAsync()).State);
        await h.DisconnectAsync();
        await h.ConnectAsync();
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
    }

    [Fact]
    public async Task EditSavedDuringAPullWins()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutB, 6);
        deck.Hold = true;
        await using var h = await SyncHarness.StartAsync(deck);
        await h.ConnectAsync(); // LayoutState is held too
        h.Deck.Release(keepHolding: true);
        await h.SettleAsync();
        Assert.Equal(SyncState.Pulling, (await h.SyncAsync()).State);

        await h.Sync.SaveLayoutAsync(Id, Layout(label: "Mine").ToJson());
        h.Deck.Release();
        await h.SettleAsync();

        Assert.Empty(h.LayoutEvents);
        Assert.Equal("Mine", (await h.LayoutAsync())!.Pages[0].Tiles[0].Label);
        Assert.Equal(new SyncInfo(SyncState.Conflict), await h.SyncAsync());
    }

    // ---- conflicts ----

    private static async Task<SyncHarness> ConflictAsync()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutA, 9, "Deck's");
        var h = await SyncHarness.StartAsync(deck, Record(Id, Layout(revision: 3, label: "Mine"), synced: 3, edited: true));
        await h.ConnectAsync();
        Assert.Equal(new SyncInfo(SyncState.Conflict), await h.SyncAsync());
        return h;
    }

    [Fact]
    public async Task ConflictResolvedForTheComputerSendsIt()
    {
        await using var h = await ConflictAsync();
        await h.Sync.ResolveAsync(Id, keepComputer: true);
        await h.SettleAsync();

        Assert.Equal("Mine", h.Deck.Pages[0].Tiles[0].Label);
        Assert.Equal(10u, h.Deck.Revision); // max(3, 9) + 1
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.False(h.Stored()!.Edited);
    }

    [Fact]
    public async Task ConflictResolvedForTheDeckPullsIt()
    {
        await using var h = await ConflictAsync();
        await h.Sync.ResolveAsync(Id, keepComputer: false);
        await h.SettleAsync();

        var layout = (await h.LayoutAsync())!;
        Assert.Equal("Deck's", layout.Pages[0].Tiles[0].Label);
        Assert.Equal(9u, layout.Revision);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Single(h.LayoutEvents);
        Assert.Equal(9u, h.Deck.Revision);
    }

    [Fact]
    public async Task ResolveWithoutConflictSendsOrPullsAllTheSame()
    {
        await using var h = await SyncedDeckAsync();
        var revision = h.Deck.Revision;
        await h.Sync.ResolveAsync(Id, keepComputer: true);
        await h.SettleAsync();
        Assert.Equal(revision + 1, h.Deck.Revision);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());

        await h.Sync.ResolveAsync(Id, keepComputer: false);
        await h.SettleAsync();
        Assert.Contains(h.Deck.Received, e => e.BodyCase == Kind.LayoutPageRequest);
        Assert.Equal(revision + 1, (await h.LayoutAsync())!.Revision);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
    }

    [Fact]
    public async Task ResolveWhileDisconnectedRunsOnTheNextConnection()
    {
        await using var h = await ConflictAsync();
        await h.DisconnectAsync();
        await h.Sync.ResolveAsync(Id, keepComputer: false);
        await h.SettleAsync();
        Assert.Equal("Mine", (await h.LayoutAsync())!.Pages[0].Tiles[0].Label);

        await h.ConnectAsync();
        Assert.Equal("Deck's", (await h.LayoutAsync())!.Pages[0].Tiles[0].Label);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
    }

    [Fact]
    public async Task SendDuringAConflictIsBusy()
    {
        await using var h = await ConflictAsync();
        var error = await Assert.ThrowsAsync<BridgeException>(() => h.Sync.SendLayoutAsync(Id));
        Assert.Equal(BridgeError.Busy, error.Code);
        Assert.Equal(new SyncInfo(SyncState.Conflict), await h.SyncAsync());
    }

    [Fact]
    public async Task LogsNeverCarryLayoutContent()
    {
        await using var h = await SyncedDeckAsync();
        await EditAndSendAsync(h, "Next");
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.NotEmpty(h.Log.Lines);
        Assert.DoesNotContain(h.Log.Lines, line => line.Contains(Secret, StringComparison.Ordinal) || line.Contains("Next", StringComparison.Ordinal));
    }
}
