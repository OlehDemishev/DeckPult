using System.Text.Json.Nodes;
using DeckPult.Core.Editor;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using static DeckPult.Tests.Layouts.Samples;

namespace DeckPult.Tests.Layouts;

public sealed class BridgeTests : IAsyncLifetime
{
    private const string Id = "dp-a1b2c3d4e5f6";
    private readonly List<JsonObject> _posted = [];
    private SyncHarness _h = null!;
    private EditorBridge _bridge = null!;

    public async Task InitializeAsync()
    {
        var deck = new FakeDeck();
        Install(deck, LayoutA, 3);
        _h = await SyncHarness.StartAsync(deck, Record(Id, Layout(revision: 3), synced: 3));
        _bridge = new EditorBridge(_h.Sync, new AppInfo("windows", "0.3.0", "de"), text =>
        {
            lock (_posted) _posted.Add(JsonNode.Parse(text)!.AsObject());
        }, _h.Log);
    }

    public async Task DisposeAsync()
    {
        _bridge.Dispose();
        await _h.DisposeAsync();
    }

    private async Task<JsonObject> RequestAsync(string text)
    {
        int before;
        lock (_posted) before = _posted.Count;
        await _bridge.HandleAsync(text);
        lock (_posted) return _posted.Skip(before).Single(m => m.ContainsKey("id"));
    }

    private Task<JsonObject> CallAsync(int id, string method, JsonObject? parameters = null)
    {
        var request = new JsonObject { ["id"] = id, ["method"] = method };
        if (parameters is not null) request["params"] = parameters;
        return RequestAsync(request.ToJsonString());
    }

    private static string? ErrorOf(JsonObject response) => (string?)response["error"]?["code"];

    private List<JsonObject> Events(string name)
    {
        lock (_posted) return _posted.Where(m => (string?)m["event"] == name).ToList();
    }

    [Fact]
    public async Task TheLiveValuesOfOneDeckAreAnsweredAndThenTold()
    {
        var memory = new TileMemory();
        var posted = new List<JsonObject>();
        using var bridge = new EditorBridge(_h.Sync, new AppInfo("windows", "0.3.0", "de"), text =>
        {
            lock (posted) posted.Add(JsonNode.Parse(text)!.AsObject());
        }, _h.Log, tiles: memory);
        void Show(string value) => memory.Remember(Id, new DeckPult.Protocol.Envelope
        {
            TileUpdate = new DeckPult.Protocol.TileUpdate { PageId = "home", KeyId = "k1", ValueText = value },
        });
        await bridge.HandleAsync("{\"id\":1,\"method\":\"app.info\"}");
        Show("1%");
        await bridge.HandleAsync("{\"id\":2,\"method\":\"tiles.get\",\"params\":{\"deviceId\":\"" + Id + "\"}}");
        lock (posted) Assert.Equal("1%", (string?)posted[^1]["result"]!["tiles"]![0]!["valueText"]);
        Show("2%");
        List<JsonObject> Told()
        {
            lock (posted) return posted.Where(m => (string?)m["event"] == "tiles.changed").ToList();
        }
        await TestWaits.UntilAsync(() => Told().Count > 0);
        Assert.Equal("2%", (string?)Told()[^1]["params"]!["tiles"]![0]!["valueText"]);
    }

    [Fact]
    public async Task AppInfoAnswersAndOpensTheEventGate()
    {
        await _h.ConnectAsync(); // events before app.info are dropped
        Assert.Empty(Events("devices.changed"));
        Assert.Empty(Events("sync.changed"));

        var info = await CallAsync(1, "app.info");
        Assert.Equal(1, (int)info["id"]!);
        Assert.Equal("windows", (string?)info["result"]!["platform"]);
        Assert.Equal("0.3.0", (string?)info["result"]!["appVersion"]);
        Assert.Equal("de", (string?)info["result"]!["language"]);

        await _h.DisconnectAsync();
        await TestWaits.UntilAsync(() => Events("devices.changed").Count > 0);
        var devices = Events("devices.changed").Last()["params"]!["devices"]!.AsArray();
        Assert.False((bool)devices.Single()!["connected"]!);

        _bridge.Reset(); // the page reloads
        lock (_posted) _posted.Clear();
        await _h.ConnectAsync();
        Assert.Empty(Events("sync.changed"));
    }

    [Fact]
    public async Task DevicesListHasEveryFieldOfTheContract()
    {
        await _h.ConnectAsync();
        _bridge.SelectDevice(Id);
        var result = (await CallAsync(2, "devices.list"))["result"]!;
        Assert.Equal(Id, (string?)result["selected"]);
        var device = result["devices"]!.AsArray().Single()!.AsObject();
        Assert.Equal(
            ["deviceId", "name", "boardId", "width", "height", "shape", "usbHid", "ble", "wifi", "connected", "link",
             "firmwareVersion", "firmwareMismatch", "light", "sync"],
            device.Select(p => p.Key));
        Assert.Equal("round", (string?)device["shape"]);
        Assert.Equal("usb", (string?)device["link"]);
        Assert.Equal(240, (int)device["width"]!);
        Assert.False((bool)device["firmwareMismatch"]!);
        Assert.Equal("synced", (string?)device["sync"]!["state"]);
        Assert.Null(device["sync"]!["progress"]);
        Assert.Null(device["sync"]!["error"]);
    }

    [Fact]
    public async Task DeviceSelectIsAnEventOnceTheEditorAsked()
    {
        _bridge.SelectDevice(Id);
        Assert.Empty(Events("device.select"));
        await CallAsync(1, "app.info");
        _bridge.SelectDevice(Id);
        Assert.Equal(Id, (string?)Events("device.select").Single()["params"]!["deviceId"]);
        _bridge.SelectDevice("../x"); // never a malformed id
        Assert.Single(Events("device.select"));
    }

    [Fact]
    public async Task LayoutRoundTripAndSendProgressAsEvents()
    {
        await _h.ConnectAsync();
        await CallAsync(1, "app.info");
        var get = (await CallAsync(2, "layout.get", new JsonObject { ["deviceId"] = Id }))["result"]!;
        Assert.Equal(LayoutA, (string?)get["layout"]!["layoutId"]);
        Assert.Equal("synced", (string?)get["sync"]!["state"]);

        var edited = Layout(revision: 3, label: "Bridge").ToJson();
        var saved = await CallAsync(3, "layout.save", new JsonObject { ["deviceId"] = Id, ["layout"] = edited });
        Assert.Equal(3, (int)saved["result"]!["layout"]!["revision"]!);
        Assert.Equal(["layout"], saved["result"]!.AsObject().Select(p => p.Key));

        var send = await CallAsync(4, "layout.send", new JsonObject { ["deviceId"] = Id });
        Assert.Empty(send["result"]!.AsObject());
        await _h.SettleAsync();
        Assert.Equal("Bridge", _h.Deck.Pages[0].Tiles[0].Label);
        await TestWaits.UntilAsync(() => Events("sync.changed").Any(e => (string?)e["params"]!["sync"]!["state"] == "synced"));
        var states = Events("sync.changed").Select(e => (string?)e["params"]!["sync"]!["state"]).ToList();
        Assert.Contains("sending", states);
        Assert.Equal("synced", states.Last());
    }

    [Fact]
    public async Task PullIsALayoutChangedEvent()
    {
        await CallAsync(1, "app.info");
        Install(_h.Deck, LayoutA, 8, "Elsewhere");
        await _h.ConnectAsync();
        await TestWaits.UntilAsync(() => Events("layout.changed").Count > 0);
        var change = Events("layout.changed").Single()["params"]!;
        Assert.Equal(Id, (string?)change["deviceId"]);
        Assert.Equal(8, (int)change["layout"]!["revision"]!);
    }

    [Fact]
    public async Task ConflictIsResolvedThroughTheBridge()
    {
        Install(_h.Deck, LayoutA, 8, "Elsewhere");
        await _h.Sync.SaveLayoutAsync(Id, Layout(revision: 3, label: "Here").ToJson());
        await _h.ConnectAsync();
        Assert.Equal(SyncState.Conflict, (await _h.SyncAsync()).State);

        Assert.Equal("bad_request", ErrorOf(await CallAsync(1, "layout.resolve", new JsonObject { ["deviceId"] = Id, ["keep"] = "both" })));
        Assert.True((await CallAsync(2, "layout.resolve", new JsonObject { ["deviceId"] = Id, ["keep"] = "computer" })).ContainsKey("result"));
        await _h.SettleAsync();
        Assert.Equal("Here", _h.Deck.Pages[0].Tiles[0].Label);
    }

    [Fact]
    public async Task IconsGoInAndComeOutAsBase64()
    {
        var (id, data) = SmallIcon;
        var put = await CallAsync(1, "icon.put", new JsonObject { ["data"] = Convert.ToBase64String(data) });
        Assert.Equal(id, (string?)put["result"]!["iconId"]);
        var get = await CallAsync(2, "icon.get", new JsonObject { ["iconId"] = id });
        Assert.Equal(data, Convert.FromBase64String((string)get["result"]!["data"]!));

        Assert.Equal("invalid_icon", ErrorOf(await CallAsync(3, "icon.put", new JsonObject { ["data"] = "not base64!" })));
        Assert.Equal("invalid_icon", ErrorOf(await CallAsync(4, "icon.put", new JsonObject { ["data"] = Convert.ToBase64String([1, 2, 3]) })));
        var tooBig = Convert.ToBase64String(new byte[IconFile.MaxBytes + 1]);
        Assert.Equal("invalid_icon", ErrorOf(await CallAsync(5, "icon.put", new JsonObject { ["data"] = tooBig })));
        Assert.Equal("not_found", ErrorOf(await CallAsync(6, "icon.get", new JsonObject { ["iconId"] = "i-00000000000000000000" })));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(7, "icon.get", new JsonObject { ["iconId"] = "../../x" })));
    }

    [Fact]
    public async Task AppApprovalAnswersWithoutAnEngine()
    {
        // This bridge has no action engine: nothing needs approval, and approving changes nothing.
        foreach (var method in new[] { "apps.approval", "apps.approve", "apps.revoke" })
        {
            var result = (await CallAsync(1, method, new JsonObject { ["app"] = "Claude" }))["result"]!;
            Assert.False((bool)result["needed"]!);
            Assert.False((bool)result["approved"]!);
        }
        Assert.Equal("bad_request", ErrorOf(await CallAsync(2, "apps.approve", new JsonObject { ["app"] = new string('x', 5000) })));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(3, "apps.approve", new JsonObject { ["app"] = "x", ["extra"] = 1 })));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(4, "apps.approval")));
    }

    [Fact]
    public async Task ParamsAreCheckedStrictly()
    {
        Assert.Equal("unknown_method", ErrorOf(await CallAsync(1, "layout.delete", new JsonObject { ["deviceId"] = Id })));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(2, "layout.get")));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(3, "layout.get", new JsonObject { ["deviceId"] = Id, ["extra"] = 1 })));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(4, "layout.get", new JsonObject { ["deviceId"] = 5 })));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(5, "layout.get", new JsonObject { ["deviceId"] = "dp-../../x" })));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(6, "app.info", new JsonObject { ["x"] = 1 })));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(7, "layout.save", new JsonObject { ["deviceId"] = Id, ["layout"] = "{}" })));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(8, "device.rename", new JsonObject { ["deviceId"] = Id, ["name"] = null })));
        Assert.Equal("bad_request", ErrorOf(await RequestAsync("{\"id\":9,\"method\":\"app.info\",\"params\":[]}")));
        Assert.Equal("bad_request", ErrorOf(await RequestAsync("{\"id\":10,\"method\":\"app.info\",\"other\":1}")));
        Assert.Equal("bad_request", ErrorOf(await RequestAsync("{\"id\":11}")));
        Assert.Equal("not_found", ErrorOf(await CallAsync(12, "layout.get", new JsonObject { ["deviceId"] = "dp-000000000000" })));
        Assert.Equal("invalid_layout", ErrorOf(await CallAsync(13, "layout.save", new JsonObject
        {
            ["deviceId"] = Id,
            ["layout"] = new JsonObject { ["format"] = 2, ["pages"] = new JsonArray() },
        })));
        var detail = (await CallAsync(14, "layout.save", new JsonObject
        {
            ["deviceId"] = Id,
            ["layout"] = new LayoutDocument(LayoutA, 3, "nowhere", Pages()).ToJson(),
        }))["error"]!["detail"];
        Assert.Equal("start page does not exist", (string?)detail);

        // Not answerable: no numeric id, not JSON, not an object. Dropped, nothing posted.
        int before;
        lock (_posted) before = _posted.Count;
        await _bridge.HandleAsync("{\"method\":\"app.info\"}");
        await _bridge.HandleAsync("{\"id\":\"1\",\"method\":\"app.info\"}");
        await _bridge.HandleAsync("not json");
        await _bridge.HandleAsync("[1,2]");
        lock (_posted) Assert.Equal(before, _posted.Count);
    }

    [Fact]
    public async Task ForgetAndRenameThroughTheBridge()
    {
        await _h.ConnectAsync();
        Assert.Equal("busy", ErrorOf(await CallAsync(1, "device.forget", new JsonObject { ["deviceId"] = Id })));
        Assert.True((await CallAsync(2, "device.rename", new JsonObject { ["deviceId"] = Id, ["name"] = "Studio" })).ContainsKey("result"));
        Assert.Equal("Studio", _h.Sync.NameOf(Id));
        Assert.Equal("bad_request", ErrorOf(await CallAsync(3, "device.rename", new JsonObject { ["deviceId"] = Id, ["name"] = new string('x', 41) })));
        await _h.DisconnectAsync();
        Assert.True((await CallAsync(4, "device.forget", new JsonObject { ["deviceId"] = Id })).ContainsKey("result"));
        Assert.Equal("not_found", ErrorOf(await CallAsync(5, "layout.send", new JsonObject { ["deviceId"] = Id })));
    }

    [Fact]
    public async Task RequestsAreAnsweredInAnyOrderWithTheirIds()
    {
        var tasks = Enumerable.Range(100, 20).Select(i => _bridge.HandleAsync(new JsonObject
        {
            ["id"] = i, ["method"] = i % 2 == 0 ? "devices.list" : "layout.get", ["params"] = i % 2 == 0 ? null : new JsonObject { ["deviceId"] = Id },
        }.ToJsonString().Replace(",\"params\":null", ""))).ToList();
        await Task.WhenAll(tasks);
        lock (_posted)
        {
            Assert.Equal(Enumerable.Range(100, 20), _posted.Select(m => (int)m["id"]!).Order());
            Assert.All(_posted, m => Assert.True(m.ContainsKey("result")));
        }
    }
}

public class EditorOriginTests
{
    [Theory]
    [InlineData("http://localhost:5173", "http://localhost:5173")]
    [InlineData("http://localhost:5173/", "http://localhost:5173")]
    [InlineData("http://127.0.0.1:8080", "http://127.0.0.1:8080")]
    [InlineData("https://localhost:5173", null)]
    [InlineData("http://example.com:5173", null)]
    [InlineData("http://localhost", null)]
    [InlineData("http://localhost:5173/index.html", null)]
    [InlineData("http://localhost:5173/?x=1", null)]
    [InlineData("http://user@localhost:5173", null)]
    [InlineData("http://LOCALHOST:5173", null)]
    [InlineData("http://localhost.evil.com:5173", null)]
    [InlineData("http://[::1]:5173", null)]
    [InlineData("", null)]
    [InlineData(null, null)]
    public void DevUrlIsLocalhostOnly(string? value, string? origin) => Assert.Equal(origin, EditorOrigin.FromDevUrl(value)?.Origin);

    [Fact]
    public void BundledOriginAcceptsOnlyItself()
    {
        var bundled = EditorOrigin.Bundled;
        Assert.Equal("https://editor.deckpult.invalid/index.html", bundled.Start.ToString());
        Assert.True(bundled.Contains("https://editor.deckpult.invalid/assets/app.js"));
        Assert.True(bundled.Contains("https://editor.deckpult.invalid/"));
        Assert.False(bundled.Contains("http://editor.deckpult.invalid/"));
        Assert.False(bundled.Contains("https://editor.deckpult.invalid.evil.com/"));
        Assert.False(bundled.Contains("https://evil.com/?https://editor.deckpult.invalid/"));
        Assert.False(bundled.Contains("https://editor.deckpult.invalid:444/"));
        Assert.False(bundled.Contains("https://x@editor.deckpult.invalid/"));
        Assert.False(bundled.Contains("about:blank"));
        Assert.False(bundled.Contains("file:///C:/index.html"));
        Assert.False(bundled.Contains(null));
        Assert.False(bundled.IsDevServer);
        Assert.True(EditorOrigin.FromDevUrl("http://localhost:5173")!.IsDevServer);
    }
}

internal static class TestWaits
{
    /// <summary>Waits for something another thread does, without a fixed sleep: polls, and only fails after 30 s.</summary>
    public static async Task UntilAsync(Func<bool> condition)
    {
        var deadline = DateTime.UtcNow.AddSeconds(30);
        while (!condition())
        {
            if (DateTime.UtcNow > deadline) throw new TimeoutException("condition not reached in 30 s");
            await Task.Yield();
            await Task.Delay(1);
        }
    }
}
