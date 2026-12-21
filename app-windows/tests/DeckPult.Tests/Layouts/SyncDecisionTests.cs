using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using static DeckPult.Tests.Layouts.Samples;
using Kind = DeckPult.Protocol.Envelope.BodyOneofCase;

namespace DeckPult.Tests.Layouts;

/// <summary>Every row of the table in docs/EDITOR.md, "Keeping computer and deck in step".</summary>
public class SyncDecisionTests
{
    private const string Id = "dp-a1b2c3d4e5f6";

    [Fact]
    public async Task DeckWithLayoutAndNoDocumentIsPulled()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutB, 5);
        deck.Rotation = 270;
        await using var h = await SyncHarness.StartAsync(deck);
        await h.ConnectAsync();

        var layout = await h.LayoutAsync();
        Assert.NotNull(layout);
        Assert.Equal(LayoutB, layout!.LayoutId);
        Assert.Equal(5u, layout.Revision);
        Assert.Equal(deck.Pages, layout.Pages);
        Assert.Equal(270u, layout.Rotation);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Equal([Kind.LayoutPageRequest, Kind.LayoutPageRequest], h.ReceivedKinds());
        var stored = h.Stored()!;
        Assert.Equal(5u, stored.SyncedRevision);
        Assert.False(stored.Edited);
        Assert.Single(h.LayoutEvents);
        Assert.Contains(h.SyncEvents, e => e.Sync.State == SyncState.Pulling);
    }

    [Fact]
    public async Task DefaultLayoutIsPulledUnderANewIdAndStaysADraft()
    {
        var deck = new FakeDeck();
        Install(deck, "default", 1);
        await using var h = await SyncHarness.StartAsync(deck);
        await h.ConnectAsync();

        var layout = (await h.LayoutAsync())!;
        Assert.True(Guid.TryParseExact(layout.LayoutId, "D", out _));
        Assert.Equal(0u, h.Stored()!.SyncedRevision);
        Assert.False(h.Stored()!.Edited);
        Assert.Equal(new SyncInfo(SyncState.Draft), await h.SyncAsync());

        // The next LayoutState (still "default") changes nothing: the document was never sent.
        h.Deck.AnnounceState();
        await h.SettleAsync();
        Assert.Equal(2, h.Deck.Received.Count);
    }

    [Fact]
    public async Task EmptyDeckAndNoDocumentIsNone()
    {
        await using var h = await SyncHarness.StartAsync();
        await h.ConnectAsync();
        Assert.Equal(SyncInfo.None, await h.SyncAsync());
        Assert.Empty(h.Deck.Received);
    }

    [Theory]
    [InlineData(true)]
    [InlineData(false)]
    public async Task DocumentNeverSentAndDeckDefaultOrEmptyIsADraft(bool deckHasDefault)
    {
        var deck = new FakeDeck();
        if (deckHasDefault) Install(deck, "default", 1);
        await using var h = await SyncHarness.StartAsync(deck, Record(Id, Layout()));
        await h.ConnectAsync();
        Assert.Equal(new SyncInfo(SyncState.Draft), await h.SyncAsync());
        Assert.Empty(h.Deck.Received);
    }

    [Fact]
    public async Task ErasedDeckGetsTheDocumentAgain()
    {
        // Sent before as revision 7; the deck lost it. Revision = max(7, 0) + 1.
        await using var h = await SyncHarness.StartAsync(seed: Record(Id, Layout(revision: 7), synced: 7));
        await h.ConnectAsync();

        Assert.Equal(LayoutA, h.Deck.LayoutId);
        Assert.Equal(8u, h.Deck.Revision);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Equal(8u, h.Stored()!.SyncedRevision);
        Assert.Equal(8u, h.Stored()!.Layout!.Revision);
    }

    [Fact]
    public async Task RequestedDocumentIsSentToADefaultDeck()
    {
        var deck = new FakeDeck();
        Install(deck, "default", 3);
        await using var h = await SyncHarness.StartAsync(deck, Record(Id, Layout(revision: 0), sendRequested: true));
        Assert.Equal(new SyncInfo(SyncState.Pending), await h.SyncAsync());
        await h.ConnectAsync();

        Assert.Equal(LayoutA, h.Deck.LayoutId);
        Assert.Equal(4u, h.Deck.Revision); // max(0, 3) + 1
        Assert.False(h.Stored()!.SendRequested);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
    }

    [Theory]
    [InlineData(false, SyncState.Synced)]
    [InlineData(true, SyncState.Draft)]
    public async Task SameRevisionChangesNothing(bool edited, SyncState expected)
    {
        var deck = new FakeDeck();
        Install(deck, LayoutA, 3);
        await using var h = await SyncHarness.StartAsync(deck, Record(Id, Layout(revision: 3), synced: 3, edited: edited));
        await h.ConnectAsync();
        Assert.Equal(new SyncInfo(expected), await h.SyncAsync());
        Assert.Empty(h.Deck.Received);
    }

    [Fact]
    public async Task SameRevisionStillGetsMissingIcons()
    {
        var (bigId, bigData) = BigIcon;
        var deck = new FakeDeck();
        Install(deck, LayoutA, 3, icons: bigId);
        await using var h = await SyncHarness.StartAsync(deck, Record(Id, Layout(revision: 3, icons: bigId), synced: 3));
        h.Store.PutIcon(bigData);
        await h.ConnectAsync();

        Assert.Equal(bigData, h.Deck.Icons[bigId]);
        Assert.DoesNotContain(Kind.LayoutBegin, h.ReceivedKinds());
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
    }

    [Fact]
    public async Task SameRevisionAndRequestedIsSent()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutA, 3);
        await using var h = await SyncHarness.StartAsync(deck,
            Record(Id, Layout(revision: 3, label: "New"), synced: 3, edited: true, sendRequested: true));
        await h.ConnectAsync();

        Assert.Equal(4u, h.Deck.Revision);
        Assert.Equal("New", h.Deck.Pages[0].Tiles[0].Label);
        var stored = h.Stored()!;
        Assert.False(stored.Edited);
        Assert.False(stored.SendRequested);
        Assert.Equal(4u, stored.SyncedRevision);
    }

    [Fact]
    public async Task OtherRevisionOfTheSameLayoutIsPulledWhenNotEdited()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutA, 9, label: "From another computer");
        await using var h = await SyncHarness.StartAsync(deck, Record(Id, Layout(revision: 3), synced: 3));
        await h.ConnectAsync();

        var layout = (await h.LayoutAsync())!;
        Assert.Equal(9u, layout.Revision);
        Assert.Equal("From another computer", layout.Pages[0].Tiles[0].Label);
        Assert.Equal(9u, h.Stored()!.SyncedRevision);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        Assert.Single(h.LayoutEvents);
    }

    [Theory]
    [InlineData(true, false)]
    [InlineData(false, true)] // sendRequested counts as edited
    public async Task OtherRevisionOfTheSameLayoutIsAConflictWhenEdited(bool edited, bool sendRequested)
    {
        var deck = new FakeDeck();
        Install(deck, LayoutA, 9);
        await using var h = await SyncHarness.StartAsync(deck,
            Record(Id, Layout(revision: 3, label: "Mine"), synced: 3, edited: edited, sendRequested: sendRequested));
        await h.ConnectAsync();

        Assert.Equal(new SyncInfo(SyncState.Conflict), await h.SyncAsync());
        Assert.Empty(h.Deck.Received);
        Assert.Equal("Mine", (await h.LayoutAsync())!.Pages[0].Tiles[0].Label);
    }

    [Fact]
    public async Task AnotherLayoutIsPulledOverADocumentNeverSentOrEdited()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutB, 2);
        await using var h = await SyncHarness.StartAsync(deck, Record(Id, Layout()));
        await h.ConnectAsync();

        Assert.Equal(LayoutB, (await h.LayoutAsync())!.LayoutId);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
    }

    [Theory]
    [InlineData(4u, false, false)] // sent before
    [InlineData(0u, true, false)]  // never sent, but edited
    [InlineData(0u, false, true)]  // never sent, but asked to be sent: counts as edited
    public async Task AnotherLayoutOverASentOrEditedDocumentIsAConflict(uint synced, bool edited, bool sendRequested)
    {
        var deck = new FakeDeck();
        Install(deck, LayoutB, 2);
        await using var h = await SyncHarness.StartAsync(deck,
            Record(Id, Layout(revision: synced), synced: synced, edited: edited, sendRequested: sendRequested));
        await h.ConnectAsync();

        Assert.Equal(new SyncInfo(SyncState.Conflict), await h.SyncAsync());
        Assert.Empty(h.Deck.Received);
        Assert.Equal(LayoutA, (await h.LayoutAsync())!.LayoutId);
    }

    [Fact]
    public async Task ProtocolMismatchSendsAndReadsNothing()
    {
        var deck = new FakeDeck(protocol: 2);
        Install(deck, LayoutB, 2);
        await using var h = await SyncHarness.StartAsync(deck, Record(Id, Layout(revision: 3), synced: 3));
        await h.ConnectAsync();
        await h.Sync.SendLayoutAsync(Id);
        await h.SettleAsync();

        Assert.Empty(h.Deck.Received);
        Assert.Equal(new SyncInfo(SyncState.Pending), await h.SyncAsync());
        Assert.True((await h.Sync.ListDevicesAsync()).Single().FirmwareMismatch);
    }
}
