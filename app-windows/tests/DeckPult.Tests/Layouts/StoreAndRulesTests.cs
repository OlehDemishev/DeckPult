using System.Text;
using System.Text.Json.Nodes;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;
using DeckPult.Protocol;
using static DeckPult.Tests.Layouts.Samples;

namespace DeckPult.Tests.Layouts;

public class IconFileTests
{
    public static TheoryData<string> Good() => [.. Directory.GetFiles(IconsDirectory("good")).Select(f => Path.GetFileName(f)!)];
    public static TheoryData<string> Bad() => [.. Directory.GetFiles(IconsDirectory("bad")).Select(f => Path.GetFileName(f)!)];

    [Theory]
    [MemberData(nameof(Good))]
    public void GoldenGoodIconsAreAccepted(string name)
    {
        var data = File.ReadAllBytes(Path.Combine(IconsDirectory("good"), name));
        Assert.Equal(name[..22], IconFile.IdOf(data));
        Assert.Null(IconFile.Problem(name[..22], data));
    }

    [Theory]
    [MemberData(nameof(Bad))]
    public void GoldenBadIconsAreRefused(string name)
    {
        var data = File.ReadAllBytes(Path.Combine(IconsDirectory("bad"), name));
        Assert.NotNull(IconFile.Problem(name[..22], data));
    }

    [Theory]
    [InlineData("i-0123456789abcdef0123", true)]
    [InlineData("i-0123456789ABCDEF0123", false)]
    [InlineData("i-0123456789abcdef012", false)]
    [InlineData("sym:play", false)]
    [InlineData("i-../../../../etc/pass", false)]
    public void UploadedIdsHaveOneExactForm(string id, bool valid) => Assert.Equal(valid, IconFile.IsUploadedId(id));
}

public class LayoutRulesTests
{
    private static string? Problem(Action<List<Page>> change, string start = "home")
    {
        var pages = Pages();
        change(pages);
        return LayoutRules.Problem(new LayoutDocument(LayoutA, 1, start, pages));
    }

    [Fact]
    public void SampleIsValid() => Assert.Null(Problem(_ => { }));

    [Fact]
    public void LimitsOfTheContractAreEnforced()
    {
        Assert.NotNull(Problem(p => p.Clear()));
        Assert.NotNull(Problem(p => p.AddRange(Enumerable.Range(0, 31).Select(i => new Page { PageId = $"p{i}" }))));
        Assert.Null(Problem(p => p.AddRange(Enumerable.Range(0, 30).Select(i => new Page { PageId = $"p{i}" }))));
        Assert.NotNull(Problem(p => p[1].PageId = "home"));
        Assert.NotNull(Problem(p => p[1].PageId = "with space"));
        Assert.NotNull(Problem(p => p[1].PageId = new string('x', 24)));
        Assert.NotNull(Problem(_ => { }, start: "nowhere"));
        Assert.NotNull(Problem(p => p[0].Tiles[1].KeyId = p[0].Tiles[0].KeyId));
        Assert.NotNull(Problem(p => p[0].Tiles[0].ColSpan = 3));
        Assert.NotNull(Problem(p => p[0].Tiles[0].RowSpan = 3));
        Assert.Null(Problem(p => p[0].Tiles[0].ColSpan = p[0].Tiles[0].RowSpan = 0)); // no span = one cell
        Assert.Null(Problem(p => p[0].Tiles[0].Col = 4));
        Assert.NotNull(Problem(p => { p[0].Tiles[0].Col = 4; p[0].Tiles[0].ColSpan = 2; })); // outside the 5 columns
        Assert.NotNull(Problem(p => p[0].Tiles[1].Col = 0)); // overlaps tile 0
        Assert.NotNull(Problem(p => p[0].Cols = 9));
        Assert.NotNull(Problem(p => p[0].Rows = 0));
        Assert.Null(Problem(p => { p[0].Cols = 0; p[0].Rows = 0; }));
        Assert.Null(Problem(p => { p[0].Cols = 0; p[0].Rows = 0; p[0].Tiles[0].Col = 6; p[0].Tiles[0].ColSpan = 2; })); // grid left to the deck: 8 x 8
        Assert.NotNull(Problem(p => { p[0].Cols = 0; p[0].Rows = 0; p[0].Tiles[0].Row = 7; p[0].Tiles[0].RowSpan = 2; }));
        Assert.NotNull(Problem(p => p[0].Tiles[0].Label = new string('é', 24))); // 48 bytes
        Assert.Null(Problem(p => p[0].Tiles[0].Label = new string('e', 47)));
        Assert.NotNull(Problem(p => p[0].Name = new string('n', 48)));
        Assert.NotNull(Problem(p => p[0].Tiles[2].TargetPageId = "missing"));
        Assert.NotNull(Problem(p => p[0].Tiles[0].IconId = new string('x', 24)));
        Assert.NotNull(Problem(p => p[0].Tiles[1].HidActions.Add(new HidAction { Hotkey = new Hotkey { Keycodes = { 1, 2, 3, 4, 5, 6, 7 } } })));
        Assert.NotNull(Problem(p =>
        {
            p[1].Cols = 8;
            p[1].Rows = 8;
            p[1].Tiles.Clear();
            for (var i = 0u; i < 65; i++) p[1].Tiles.Add(Tile($"t{i}", i % 8, i / 8 % 8, ""));
        }));
    }

    [Fact]
    public void RotationIsQuarterTurnsAndPartOfTheContent()
    {
        var turned = new LayoutDocument(LayoutA, 1, "home", Pages(), 90);
        Assert.Null(LayoutRules.Problem(turned));
        Assert.Equal(90u, LayoutDocument.FromJson(turned.ToJson()).Rotation);
        Assert.Equal(90u, turned.With(revision: 2).Rotation);
        Assert.NotEqual(new LayoutDocument(LayoutA, 1, "home", Pages()).ContentKey, turned.ContentKey);
        Assert.NotNull(LayoutRules.Problem(new LayoutDocument(LayoutA, 1, "home", Pages(), 45)));
        Assert.Throws<LayoutException>(() => LayoutDocument.FromJson(Mutate(turned.ToJson(), o => o["rotation"] = "90")));
    }

    [Fact]
    public void PageTooLargeForOneMessageIsRefused()
    {
        Assert.NotNull(Problem(p => p[0].Tiles[1].HidActions.Add(new HidAction { Text = new string('x', LinkLimits.MaxEnvelopeBytes) })));
    }

    [Fact]
    public void DocumentsAreReadStrictly()
    {
        var good = Layout().ToJson();
        Assert.Equal(Layout().ContentKey, LayoutDocument.FromJson(good).ContentKey);
        Assert.Throws<LayoutException>(() => LayoutDocument.FromJson(Mutate(good, o => o["format"] = 2)));
        Assert.Throws<LayoutException>(() => LayoutDocument.FromJson(Mutate(good, o => o.Remove("format"))));
        Assert.Throws<LayoutException>(() => LayoutDocument.FromJson(Mutate(good, o => o["extra"] = 1)));
        Assert.Throws<LayoutException>(() => LayoutDocument.FromJson(Mutate(good, o => o["revision"] = -1)));
        Assert.Throws<LayoutException>(() => LayoutDocument.FromJson(Mutate(good, o => o["pages"]![0]!["bogus"] = 1)));
        Assert.Throws<LayoutException>(() => LayoutDocument.FromJson(Mutate(good, o => o["pages"] = "x")));
        Assert.Throws<LayoutException>(() => LayoutDocument.FromJson("[]"));
        // Canonical proto3 JSON: enum names, camelCase.
        var tile = good["pages"]![0]!["tiles"]![0]!.AsObject();
        Assert.Equal("TILE_KIND_HID", (string?)tile["kind"]);
        Assert.Equal("sym:play", (string?)tile["iconId"]);
    }

    private static JsonObject Mutate(JsonObject source, Action<JsonObject> change)
    {
        var copy = JsonNode.Parse(source.ToJsonString())!.AsObject();
        change(copy);
        return copy;
    }
}

public sealed class LayoutStoreTests : IDisposable
{
    private const string Id = "dp-a1b2c3d4e5f6";
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "deckpult-tests", Guid.NewGuid().ToString("N"));
    private readonly RecordingLog _log = new();

    public void Dispose()
    {
        try
        {
            Directory.Delete(_dir, recursive: true);
        }
        catch (IOException)
        {
        }
    }

    [Fact]
    public void RecordsRoundTrip()
    {
        var store = new LayoutStore(_dir, _log);
        var hello = new Hello { DeviceId = Id, BoardId = "es3c35p", Width = 480, Height = 320, ProtocolVersion = 1 };
        store.SaveDeck(new DeckRecord(Id) { Name = "Desk", Hello = hello, Layout = Layout(revision: 4), SyncedRevision = 4, Edited = true, SendRequested = true });

        var record = new LayoutStore(_dir, _log).LoadDecks().Single();
        Assert.Equal("Desk", record.Name);
        Assert.Equal(hello, record.Hello);
        Assert.Equal(Layout(revision: 4).ContentKey, record.Layout!.ContentKey);
        Assert.Equal((4u, true, true), (record.SyncedRevision, record.Edited, record.SendRequested));
        Assert.Empty(Directory.GetFiles(store.DecksDirectory, "*.tmp"));
    }

    [Fact]
    public void UnreadableFilesBecomeBadAndAreNeverOverwritten()
    {
        var store = new LayoutStore(_dir, _log);
        store.SaveDeck(new DeckRecord("dp-000000000001") { Layout = Layout() });
        var path = Path.Combine(store.DecksDirectory, Id + ".json");
        File.WriteAllText(path, "{ not json");
        Assert.Single(store.LoadDecks());
        Assert.Equal("{ not json", File.ReadAllText(path + ".bad"));
        Assert.False(File.Exists(path));
        Assert.Contains(_log.Lines, l => l.Contains(".bad", StringComparison.Ordinal));

        // A second bad file of the same deck keeps the first one.
        File.WriteAllText(path, "{\"deviceId\":\"" + Id + "\",\"layout\":{\"format\":2,\"pages\":[]}}");
        store.LoadDecks();
        Assert.Equal("{ not json", File.ReadAllText(path + ".bad"));
        Assert.True(File.Exists(path + ".2.bad"));

        // A file that names another deck is not taken for this one.
        File.WriteAllText(path, "{\"deviceId\":\"dp-ffffffffffff\"}");
        Assert.DoesNotContain(store.LoadDecks(), r => r.DeviceId == Id);
        Assert.True(File.Exists(path + ".3.bad"));
    }

    [Fact]
    public void LeftoversOfInterruptedWritesAreRemovedAndOddNamesIgnored()
    {
        var store = new LayoutStore(_dir, _log);
        store.SaveDeck(new DeckRecord(Id));
        File.WriteAllText(Path.Combine(store.DecksDirectory, Id + ".json.1234.tmp"), "half");
        File.WriteAllText(Path.Combine(store.DecksDirectory, "notes.json"), "{}");
        Assert.Single(store.LoadDecks());
        Assert.Empty(Directory.GetFiles(store.DecksDirectory, "*.tmp"));
        Assert.True(File.Exists(Path.Combine(store.DecksDirectory, "notes.json")));
    }

    [Fact]
    public void IdsAreCheckedBeforeTheyBecomePaths()
    {
        var store = new LayoutStore(_dir, _log);
        Assert.Throws<ArgumentException>(() => store.SaveDeck(new DeckRecord("../../evil")));
        Assert.Throws<ArgumentException>(() => store.DeleteDeck("dp-A1B2C3D4E5F6"));
        Assert.Throws<ArgumentException>(() => store.ReadIcon("i-../../../etc/passwd"));
        Assert.Throws<ArgumentException>(() => store.HasIcon("sym:play"));
    }

    [Fact]
    public void IconsAreValidatedAndDamagedOnesSetAside()
    {
        var store = new LayoutStore(_dir, _log);
        var (id, data) = SmallIcon;
        Assert.Equal(id, store.PutIcon(data));
        Assert.Equal(data, store.ReadIcon(id));
        Assert.Throws<ArgumentException>(() => store.PutIcon([1, 2, 3]));
        Assert.False(store.PutIcon("i-00000000000000000000", data)); // does not fit the id

        File.WriteAllBytes(Path.Combine(store.IconsDirectory, id + ".dpi"), data[..^1]);
        Assert.Null(store.ReadIcon(id));
        Assert.True(File.Exists(Path.Combine(store.IconsDirectory, id + ".dpi.bad")));
    }

    [Fact]
    public async Task UnusedIconsAreDeletedAtStart()
    {
        var (usedId, usedData) = SmallIcon;
        var (unusedId, unusedData) = BigIcon;
        var store = new LayoutStore(_dir, _log);
        store.PutIcon(usedData);
        store.PutIcon(unusedData);
        store.SaveDeck(Record(Id, Layout(icons: usedId)));

        await using var sync = new LayoutSync(new FakeDeck(), store, null, new Link.FakeTimeProvider(), _log);
        sync.Start();
        await sync.SettleAsync();
        Assert.True(store.HasIcon(usedId));
        Assert.False(store.HasIcon(unusedId));
    }
}

public class DeckDirectoryTests
{
    private const string Id = "dp-a1b2c3d4e5f6";

    [Fact]
    public async Task KnownDecksAreRememberedWithTheirLastHello()
    {
        var directory = Path.Combine(Path.GetTempPath(), "deckpult-tests", Guid.NewGuid().ToString("N"));
        try
        {
            await using (var h = await SyncHarness.StartAsync(directory: directory))
            {
                await h.ConnectAsync();
                var device = (await h.Sync.ListDevicesAsync()).Single();
                Assert.True(device.Connected);
                Assert.Equal(LinkKind.Usb, device.Link);
                Assert.Equal("DeckPult E5F6", device.Name);
                await h.Sync.RenameAsync(Id, "  Desk  ");
                Assert.Equal("Desk", h.Sync.NameOf(Id));
            }

            await using var again = await SyncHarness.StartAsync(directory: directory);
            var known = (await again.Sync.ListDevicesAsync()).Single();
            Assert.False(known.Connected);
            Assert.Null(known.Link);
            Assert.Equal("Desk", known.Name);
            Assert.Equal("esp32-2424s012", known.Hello!.BoardId);
            Assert.Equal(SyncInfo.None, known.Sync);
        }
        finally
        {
            Directory.Delete(directory, recursive: true);
        }
    }

    [Fact]
    public async Task NamesAreTrimmedLimitedAndCanGoBackToTheDefault()
    {
        await using var h = await SyncHarness.StartAsync();
        await h.ConnectAsync();
        await h.Sync.RenameAsync(Id, new string('ж', 40));
        Assert.Equal(BridgeError.BadRequest, (await Assert.ThrowsAsync<BridgeException>(() => h.Sync.RenameAsync(Id, new string('ж', 41)))).Code);
        Assert.Equal(BridgeError.BadRequest, (await Assert.ThrowsAsync<BridgeException>(() => h.Sync.RenameAsync(Id, "a\nb"))).Code);
        await h.Sync.RenameAsync(Id, "   ");
        Assert.Equal("DeckPult E5F6", h.Sync.NameOf(Id));
        Assert.Null(h.Stored()!.Name);
        Assert.Equal(BridgeError.NotFound, (await Assert.ThrowsAsync<BridgeException>(() => h.Sync.RenameAsync("dp-000000000000", "x"))).Code);
    }

    [Fact]
    public async Task DefaultNamesUseTheEndOfTheId()
    {
        var hello = new Hello { DeviceId = "dp-00000000beef", BoardId = "esp32-2424s012" };
        await using var h = await SyncHarness.StartAsync(seed: Record("dp-00000000beef", null, hello: hello));
        await h.ConnectAsync();
        Assert.Equal("DeckPult E5F6", h.Sync.NameOf(Id));
        Assert.Equal("DeckPult BEEF", h.Sync.NameOf("dp-00000000beef"));
    }

    [Fact]
    public async Task ForgettingDeletesDocumentNameAndWifiKey()
    {
        var keys = new MemoryLinkKeyStore();
        keys.Set(Id, new byte[32]);
        await using var h = await SyncHarness.StartAsync(seed: Record(Id, Layout()), keys: keys);
        await h.ConnectAsync();
        Assert.Equal(BridgeError.Busy, (await Assert.ThrowsAsync<BridgeException>(() => h.Sync.ForgetAsync(Id))).Code);

        await h.DisconnectAsync();
        await h.Sync.ForgetAsync(Id);
        Assert.Empty(await h.Sync.ListDevicesAsync());
        Assert.Null(h.Stored());
        Assert.Null(keys.Get(Id));
        Assert.Equal(BridgeError.NotFound, (await Assert.ThrowsAsync<BridgeException>(() => h.Sync.GetLayoutAsync(Id))).Code);
    }

    [Fact]
    public async Task SavingKeepsTheAppsIdAndRevision()
    {
        await using var h = await SyncHarness.StartAsync();
        await h.ConnectAsync();

        var first = await h.Sync.SaveLayoutAsync(Id, Layout(layoutId: "default", revision: 99).ToJson());
        Assert.True(Guid.TryParseExact(first.LayoutId, "D", out _));
        Assert.Equal(0u, first.Revision);
        Assert.True(h.Stored()!.Edited);

        var json = Layout(layoutId: first.LayoutId, revision: 50, label: "Changed").ToJson();
        var second = await h.Sync.SaveLayoutAsync(Id, json);
        Assert.Equal((first.LayoutId, 0u), (second.LayoutId, second.Revision));

        var stale = Layout(layoutId: LayoutB).ToJson();
        Assert.Equal(BridgeError.InvalidLayout, (await Assert.ThrowsAsync<BridgeException>(() => h.Sync.SaveLayoutAsync(Id, stale))).Code);
        var broken = new LayoutDocument(first.LayoutId, 0, "nowhere", Pages()).ToJson();
        Assert.Equal(BridgeError.InvalidLayout, (await Assert.ThrowsAsync<BridgeException>(() => h.Sync.SaveLayoutAsync(Id, broken))).Code);
        Assert.Equal("Changed", (await h.LayoutAsync())!.Pages[0].Tiles[0].Label);
    }

    [Fact]
    public async Task SavingTheSameContentDoesNotMarkItEdited()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutA, 3);
        await using var h = await SyncHarness.StartAsync(deck, Record(Id, Layout(revision: 3), synced: 3));
        await h.ConnectAsync();
        await h.Sync.SaveLayoutAsync(Id, Layout(revision: 3).ToJson());
        Assert.False(h.Stored()!.Edited);
        Assert.Equal(new SyncInfo(SyncState.Synced), await h.SyncAsync());
        await h.Sync.SaveLayoutAsync(Id, Layout(revision: 3, label: "x").ToJson());
        Assert.Equal(new SyncInfo(SyncState.Draft), await h.SyncAsync());
    }

    [Fact]
    public async Task UnwritableStoreAnswersStorageAndChangesNothing()
    {
        await using var h = await SyncHarness.StartAsync(seed: Record(Id, Layout()));
        var decks = Path.Combine(h.Directory, "decks");
        Directory.Delete(decks, recursive: true);
        File.WriteAllText(decks, "a file where the folder should be");
        var error = await Assert.ThrowsAsync<BridgeException>(() => h.Sync.SaveLayoutAsync(Id, Layout(label: "Lost?").ToJson()));
        Assert.Equal(BridgeError.Storage, error.Code);
        Assert.Equal("Hello", (await h.LayoutAsync())!.Pages[0].Tiles[0].Label);
        File.Delete(decks);
    }

    [Fact]
    public void ContentKeyIgnoresIdAndRevisionOnly()
    {
        Assert.Equal(Layout(LayoutA, 1).ContentKey, Layout(LayoutB, 7).ContentKey);
        Assert.NotEqual(Layout(label: "a").ContentKey, Layout(label: "b").ContentKey);
        Assert.Contains(Secret, Encoding.UTF8.GetString(Encoding.UTF8.GetBytes(Layout().ContentKey)));
    }
}
