using System.Net.WebSockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using DeckPult.Core.Actions;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Core.Plugins;
using DeckPult.Core.Wifi;
using DeckPult.Protocol;
using DeckPult.Tests.Actions;
using Xunit;

namespace DeckPult.Tests.Plugins;

public sealed class PluginTests : IAsyncLifetime
{
    private const string Dev = "dp-112233445566";
    private readonly string _dir = Path.Combine(Path.GetTempPath(), $"dp-plugins-{Guid.NewGuid():N}");
    private readonly FakeActionLinks _links = new();
    private readonly List<PluginClient> _clients = [];
    private PluginHub _hub = null!;
    private ActionEngine _engine = null!;

    private sealed class NoLog : ILinkLog
    {
        public void Write(LogLevel level, string message) { }
    }

    /// <summary>Turns every byte around: enough to see that nothing is stored as it is.</summary>
    private sealed class FlipProtector : ISecretProtector
    {
        public bool Broken { get; set; }
        public byte[] Protect(byte[] plain) => Broken ? throw new CryptographicException() : plain.Select(b => (byte)~b).ToArray();
        public byte[] Unprotect(byte[] data) => Broken ? throw new CryptographicException() : data.Select(b => (byte)~b).ToArray();
    }

    private readonly FlipProtector _protector = new();
    private string SettingsFile => Path.Combine(_dir, "plugin-settings.json");
    private PluginSettings OpenSettings() => new(SettingsFile, _protector, new NoLog());

    public Task InitializeAsync()
    {
        Directory.CreateDirectory(_dir);
        Connect();
        Open();
        return Task.CompletedTask;
    }

    private void Open()
    {
        _hub = new PluginHub(_links, OpenSettings(), "uk", new NoLog());
        _hub.Start();
        _engine = new ActionEngine(new HostActionStore(_dir), _links, new FakeExecutor(), plugins: _hub);
    }

    public async Task DisposeAsync()
    {
        foreach (var client in _clients) client.Dispose();
        _engine.Dispose();
        await _hub.DisposeAsync();
        Directory.Delete(_dir, true);
    }

    private void Connect() => _links.DeckList.Add(new DeckSnapshot(Dev, new Hello { DeviceId = Dev }, LinkKind.Usb, [LinkKind.Usb], false));

    private static async Task Until(Func<bool> condition, Func<string>? why = null, int seconds = 5)
    {
        for (var i = 0; i < seconds * 100 && !condition(); i++) await Task.Delay(10);
        Assert.True(condition(), why?.Invoke());
    }

    private static JsonObject J(string json) => (JsonObject)JsonNode.Parse(json)!;

    /// <summary>A plugin executable's end of the connection.</summary>
    private sealed class PluginClient : IDisposable
    {
        private readonly ClientWebSocket _socket = new();
        private readonly List<JsonObject> _received = [];
        public bool Closed { get; private set; }

        public async Task OpenAsync(int port)
        {
            await _socket.ConnectAsync(new Uri($"ws://127.0.0.1:{port}/"), default);
            _ = Task.Run(async () =>
            {
                var buffer = new byte[256 * 1024];
                try
                {
                    while (true)
                    {
                        var length = 0;
                        WebSocketReceiveResult part;
                        do
                        {
                            part = await _socket.ReceiveAsync(new ArraySegment<byte>(buffer, length, buffer.Length - length), default);
                            length += part.Count;
                        }
                        while (!part.EndOfMessage);
                        if (part.MessageType == WebSocketMessageType.Close) break;
                        lock (_received) _received.Add(J(Encoding.UTF8.GetString(buffer, 0, length)));
                    }
                }
                catch (Exception)
                {
                    // Closed by the hub or by the test.
                }
                Closed = true;
            });
        }

        public Task SendAsync(string json) => _socket.SendAsync(Encoding.UTF8.GetBytes(json), WebSocketMessageType.Text, true, default);
        public Task SendAsync(JsonObject json) => SendAsync(json.ToJsonString());

        public List<JsonObject> Events(string name)
        {
            lock (_received) return _received.Where(m => (string?)m["event"] == name).ToList();
        }

        public void Dispose() => _socket.Dispose();
    }

    private async Task<PluginClient> Client(params string[] ids)
    {
        var client = new PluginClient();
        _clients.Add(client);
        await client.OpenAsync(_hub.Port);
        await client.SendAsync(new JsonObject
        {
            ["event"] = "register",
            ["token"] = _hub.Token,
            ["plugins"] = new JsonArray(ids.Select(i => (JsonNode)new JsonObject { ["id"] = i, ["name"] = i }).ToArray()),
        });
        await Until(() => client.Events("registered").Count == 1);
        return client;
    }

    private static HostAction Plugin(string pluginId, string actionId = "a", string parameters = "{}") =>
        new("plugin", PluginId: pluginId, ActionId: actionId, PluginParams: J(parameters));

    private void Bind(params (string Key, HostAction Action)[] bindings) =>
        _engine.SaveConfig(Dev, new HostActionsConfig(bindings.ToDictionary(b => b.Key, b => b.Action)));

    private void Press(string key, string page = "home", PressType press = PressType.Down) =>
        _links.Emit(Dev, new Envelope { KeyEvent = new KeyEvent { PageId = page, KeyId = key, Press = press } });

    private List<Envelope> Sent()
    {
        lock (_links.Sent) return _links.Sent.Select(s => s.Body).ToList();
    }

    private List<string> Pages() => Sent().Where(e => e.BodyCase == Envelope.BodyOneofCase.ActivePage).Select(e => e.ActivePage.PageId).ToList();

    [Fact]
    public async Task APluginGetsItsOwnSettingsAndEventsOnly()
    {
        _hub.SaveSettings("mail", J("""{"password":"secret"}"""));
        _hub.SaveSettings("smart-home", J("""{"token":"t"}"""));
        Bind(("home/m", Plugin("mail", "unread", """{"account":"a"}""")), ("home/s", Plugin("smart-home")));
        var mail = await Client("mail", "bad id", "mail");
        var other = await Client("mail", "smart-home"); // "mail" is taken
        Assert.Equal("""{"mail":{"password":"secret"}}""", mail.Events("registered")[0]["settings"]!.ToJsonString());
        Assert.Equal("""{"smart-home":{"token":"t"}}""", other.Events("registered")[0]["settings"]!.ToJsonString());
        Assert.Equal("uk", (string?)mail.Events("registered")[0]["language"]);
        Assert.Equal(Dev, (string?)mail.Events("registered")[0]["devices"]![0]!["deviceId"]);
        Assert.Equal(["mail", "smart-home"], _hub.Manifests().Select(m => (string?)m!["id"]));

        Press("m");
        await Until(() => mail.Events("keyDown").Count == 1);
        var key = mail.Events("keyDown")[0];
        Assert.Equal(("home", "m", "unread", """{"account":"a"}"""),
            ((string?)key["pageId"], (string?)key["keyId"], (string?)key["actionId"], key["params"]!.ToJsonString()));
        Press("m", press: PressType.Long);
        Press("m", press: PressType.Up);
        await Until(() => mail.Events("keyUp").Count == 1);
        Assert.Equal("m", (string?)mail.Events("keyLong").Single()["keyId"]);
        Assert.Single(mail.Events("keyDown"));
        _links.Emit(Dev, new Envelope { EncoderEvent = new EncoderEvent { PageId = "home", EncoderId = "s", Delta = -3, Layer = 1 } });
        await Until(() => other.Events("encoder").Count == 1);
        Assert.Equal((-3, 1, false), ((int)other.Events("encoder")[0]["delta"]!, (int)other.Events("encoder")[0]["layer"]!, (bool)other.Events("encoder")[0]["pressed"]!));

        // Another plugin's settings cannot be changed.
        await other.SendAsync("""{"event":"saveSettings","pluginId":"mail","settings":{"password":"x"}}""");
        await other.SendAsync("""{"event":"saveSettings","pluginId":"smart-home","settings":{"token":"n"}}""");
        await Until(() => other.Events("settingsChanged").Count == 1);
        Assert.Equal("secret", (string?)_hub.EditorSettings("mail")["password"]);
        Assert.Empty(other.Events("keyDown"));
        Assert.Empty(mail.Events("settingsChanged"));
    }

    [Fact]
    public async Task OnlyAPluginWithTheTokenIsServed()
    {
        async Task<PluginClient> Raw(string first)
        {
            var client = new PluginClient();
            _clients.Add(client);
            await client.OpenAsync(_hub.Port);
            await client.SendAsync(first);
            return client;
        }
        foreach (var first in new[] { """{"event":"register","token":"no","plugins":[]}""", """{"event":"register"}""", "nonsense",
                     $$"""{"event":"switchPage","token":"{{_hub.Token}}","deviceId":"{{Dev}}","pageId":"x"}""" })
        {
            var refused = await Raw(first);
            await Until(() => refused.Closed);
            Assert.Empty(refused.Events("registered"));
        }
        Assert.False(_hub.Connected);
        Assert.Empty(Sent());

        // A web page always sends its Origin.
        using var page = new ClientWebSocket();
        page.Options.SetRequestHeader("Origin", "https://evil.example");
        await Assert.ThrowsAsync<WebSocketException>(() => page.ConnectAsync(new Uri($"ws://127.0.0.1:{_hub.Port}/"), default));

        var twice = await Client("mail");
        await twice.SendAsync(new JsonObject { ["event"] = "register", ["token"] = _hub.Token });
        await Until(() => twice.Closed && !_hub.Connected);
    }

    [Fact]
    public async Task TilesAreSentWithinTheDecksLimits()
    {
        var client = await Client("mail");
        var tile = new JsonObject
        {
            ["event"] = "setTile", ["deviceId"] = Dev, ["pageId"] = "home", ["keyId"] = "m", ["label"] = new string('ї', 40),
            ["valueText"] = new string('ї', 40), ["bgColor"] = 0xFF8800, ["progress"] = 3, ["toggleState"] = true,
        };
        await client.SendAsync(tile);
        await client.SendAsync($$"""{"event":"setTile","deviceId":"{{Dev}}","pageId":"home","keyId":"n","bgColor":-1,"progress":"x"}""");
        await client.SendAsync($$"""{"event":"switchPage","deviceId":"{{Dev}}","pageId":"dev"}""");
        await Until(() => Sent().Count == 3);
        var full = Sent()[0].TileUpdate;
        Assert.Equal((new string('ї', 23), new string('ї', 15), 0xFF8800u, 1f, true), (full.Label, full.ValueText, full.BgColor, full.Progress, full.ToggleState));
        Assert.Equal(new TileUpdate { PageId = "home", KeyId = "n" }, Sent()[1].TileUpdate);
        Assert.Equal(["dev"], Pages());
    }

    [Fact]
    public async Task TilesAppearAndDisappear()
    {
        Bind(("home/m", Plugin("mail")), ("home/n", Plugin("mail", "b")));
        var client = await Client("mail");
        await Until(() => client.Events("willAppear").Count == 2);
        Bind(("home/m", Plugin("mail")), ("home/n", Plugin("mail", "c")));
        await Until(() => client.Events("willAppear").Count == 4);
        Assert.Equal("b", (string?)Assert.Single(client.Events("willDisappear"))["actionId"]);
        _links.Emit(Dev, new Envelope { LayoutState = new LayoutState() });
        await Until(() => client.Events("willAppear").Count == 6);
        _links.RaiseChanged();
        _links.DeckList.Clear();
        _links.RaiseChanged();
        await Until(() => client.Events("willDisappear").Count == 3);
    }

    [Fact]
    public async Task ARequestIsShownAndAnsweredButOnlyForOwnPlugins()
    {
        var changes = 0;
        _hub.RequestsChanged += () => Interlocked.Increment(ref changes);
        var client = await Client("claude-code");
        await client.SendAsync("""{"event":"request","pluginId":"mail","request":{"id":"1","title":"x"}}""");
        await client.SendAsync(new JsonObject
        {
            ["event"] = "request", ["pluginId"] = "claude-code",
            ["request"] = new JsonObject { ["id"] = "r1", ["title"] = "Bash", ["source"] = "alpha", ["detail"] = new string('x', 600), ["position"] = 5, ["count"] = 2 },
        });
        await Until(() => _hub.Requests.Count == 1);
        var request = _hub.Requests[0];
        Assert.Equal(("claude-code", "r1", 2, 2), (request.PluginId, request.RequestId, request.Position, request.Count));
        Assert.Equal(new string('x', 499) + "…", request.Detail);

        await client.SendAsync("""{"event":"request","pluginId":"claude-code","request":{"id":"r2","title":"Edit"}}""");
        await Until(() => _hub.Requests[0].RequestId == "r2");
        _hub.Answer(request, allow: true); // has gone meanwhile
        _hub.Answer(_hub.Requests[0], allow: false);
        Assert.Empty(_hub.Requests);
        await Until(() => client.Events("answerRequest").Count == 1);
        Assert.Equal(("r2", "deny"), ((string?)client.Events("answerRequest")[0]["requestId"], (string?)client.Events("answerRequest")[0]["verdict"]));

        await client.SendAsync("""{"event":"request","pluginId":"claude-code","request":{"id":"r3","title":"Edit"}}""");
        await Until(() => _hub.Requests.Count == 1);
        client.Dispose();
        await Until(() => _hub.Requests.Count == 0 && changes == 5);
    }

    [Fact]
    public async Task AHeldPageStaysUntilThePluginLetsGo()
    {
        _engine.SaveConfig(Dev, new HostActionsConfig(appRules: [new AppRule("a", "claude", "claude"), new AppRule("b", "mail", "mail")]));
        var client = await Client("claude-code");
        var hold = $$"""{"event":"holdPage","deviceId":"{{Dev}}","pageId":"requests"}""";
        var letGo = $$"""{"event":"holdPage","deviceId":"{{Dev}}","pageId":null}""";
        _engine.HandleActiveAppChanged("claude", null);
        await client.SendAsync(hold);
        await client.SendAsync(hold);
        await Until(() => Pages().Count == 2);
        // Another application in front does not take the request away, but the deck returns to its page.
        _engine.HandleActiveAppChanged("mail", null);
        var other = await Client("mail");
        await other.SendAsync(letGo); // not its page
        await client.SendAsync(letGo);
        await Until(() => Pages().Count == 3);
        Assert.Equal(["claude", "requests", "mail"], Pages());

        // A key tells which page the deck is on, but not one on the held page. A plugin that goes away lets go.
        Press("k", "home");
        await client.SendAsync(hold);
        await Until(() => Pages().Count == 4);
        Press("ok", "requests");
        client.Dispose();
        await Until(() => Pages().Count == 5);
        Assert.Equal(["claude", "requests", "mail", "requests", "home"], Pages());
    }

    [Fact]
    public void SettingsAreEncryptedMergedAndSurviveDamage()
    {
        _hub.SaveSettings("mail", J("""{"password":"secret","port":993}"""));
        _hub.SaveSettings("mail", J("""{"port":995,"host":null}"""));
        Assert.DoesNotContain("secret", File.ReadAllText(SettingsFile));
        Assert.Equal("""{"password":"secret","port":995,"host":null}""", OpenSettings().Get("mail").ToJsonString());

        // A failed save changes nothing.
        _protector.Broken = true;
        Assert.Equal(BridgeError.Storage, Assert.Throws<BridgeException>(() => _hub.SaveSettings("mail", J("""{"port":1}"""))).Code);
        Assert.Equal(995, (int)_hub.EditorSettings("mail")["port"]!);
        // What cannot be decrypted now stays in the file when others are saved.
        var locked = OpenSettings();
        Assert.False(locked.Has("mail"));
        _protector.Broken = false;
        locked.Merge("gemini", J("""{"a":1}"""));
        Assert.True(OpenSettings().Has("mail"));

        File.WriteAllText(SettingsFile, "{broken");
        Assert.False(OpenSettings().Has("mail"));
        Assert.Equal("{broken", File.ReadAllText(Assert.Single(Directory.GetFiles(_dir, "*.bad"))));
        Assert.Throws<BridgeException>(() => _hub.SaveSettings("../x", new JsonObject()));
    }

    [Fact]
    public async Task TheEditorNeitherSeesNorChangesPrivateFields()
    {
        var client = await Client("smart-home");
        await client.SendAsync("""{"event":"saveSettings","pluginId":"smart-home","settings":{"_matter":"key","url":"u"}}""");
        await Until(() => client.Events("settingsChanged").Count == 1);
        Assert.Equal("""{"url":"u"}""", _hub.EditorSettings("smart-home").ToJsonString());
        Assert.Equal("""{"url":"v"}""", _hub.SaveEditorSettings("smart-home", J("""{"_matter":"stolen","url":"v"}""")).ToJsonString());
        await Until(() => client.Events("settingsChanged").Count == 2);
        Assert.Equal("""{"_matter":"key","url":"v"}""", client.Events("settingsChanged")[1]["settings"]!.ToJsonString());
    }

    // ---- the plugin host as a process ----

    private static string? BuiltHost()
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            var script = Path.Combine(dir.FullName, "plugin-host", "dist", "plugin-host", "src", "index.js");
            if (File.Exists(script)) return script;
        }
        return null;
    }

    private sealed class BuiltHostFactAttribute : FactAttribute
    {
        public BuiltHostFactAttribute()
        {
            if (PluginHostProcess.FindNode() is null || BuiltHost() is null) Skip = "node or a built plugin-host (npm ci && npm run build) not found";
        }
    }

    /// <summary>The built plugin host, started as the app starts it: a key on the deck answers a waiting Claude Code hook.</summary>
    [BuiltHostFact]
    public async Task AKeyPressReachesAPluginInTheBuiltHost()
    {
        var free = new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback, 0);
        free.Start();
        var hookPort = ((System.Net.IPEndPoint)free.LocalEndpoint).Port;
        free.Stop();
        _hub.SaveSettings("claude-code", new JsonObject { ["hookPort"] = hookPort });
        Bind(("home/status", Plugin("claude-code", "status")), ("home/ok", Plugin("claude-code", "confirm")));
        string? Shown() => Sent().Select(e => e.TileUpdate).LastOrDefault(t => t?.KeyId == "status")?.ValueText;

        // The hook secret must not land in the real home folder.
        var home = Path.Combine(_dir, "home");
        Directory.CreateDirectory(home);
        await using var host = new PluginHostProcess(new PluginHostProcess.Options(PluginHostProcess.FindNode(), BuiltHost())
        {
            Environment = new Dictionary<string, string> { ["HOME"] = home, ["USERPROFILE"] = home },
            RestartDelays = [],
        }, new NoLog());
        host.Start(_hub.Port, _hub.Token);
        await Until(() => Shown() == "Очікує", () => string.Join('\n', host.RecentOutput), 30);
        Assert.Null(host.Problem);
        Assert.Equal(6, _hub.Manifests().Count);

        var secret = File.ReadAllText(Path.Combine(home, ".deckpult", $"claude-hook-{hookPort}.header")).Trim().Split(": ");
        using var http = new HttpClient();
        http.DefaultRequestHeaders.Add(secret[0], secret[1]);
        Task<HttpResponseMessage> Ask() => http.PostAsync($"http://127.0.0.1:{hookPort}/hook/permission",
            new StringContent("""{"session_id":"s1","tool_name":"Bash","cwd":"/w/alpha","tool_input":{"command":"rm -rf build"}}"""));
        async Task<string?> Verdict(Task<HttpResponseMessage> answer) =>
            (string?)J(await (await answer).Content.ReadAsStringAsync())["hookSpecificOutput"]!["decision"]!["behavior"];

        var first = Ask();
        await Until(() => _hub.Requests.Count == 1);
        await Until(() => Pages().LastOrDefault() == "home"); // the page with Confirm opens by itself
        await Task.Delay(1100); // Confirm is ignored in the first second.
        Press("ok");
        Assert.Equal("allow", await Verdict(first));

        var second = Ask();
        await Until(() => _hub.Requests.Count == 1 && _hub.Requests[0].Detail == "rm -rf build");
        _hub.Answer(_hub.Requests[0], allow: false);
        Assert.Equal("deny", await Verdict(second));

        // Closing its stdin is enough.
        var clock = System.Diagnostics.Stopwatch.StartNew();
        await host.DisposeAsync();
        Assert.Null(host.ProcessId);
        Assert.True(clock.Elapsed < TimeSpan.FromSeconds(2.4), $"took {clock.Elapsed}");
    }

    [BuiltHostFact]
    public async Task AHostThatEndsIsStartedAgainAFewTimes()
    {
        var script = Path.Combine(_dir, "ends.js");
        File.WriteAllText(script, "console.log('x'.repeat(5000)); console.error('port ' + process.env.DECKPULT_PLUGIN_PORT); process.exit(7)");
        await using var host = new PluginHostProcess(new PluginHostProcess.Options(PluginHostProcess.FindNode(), script)
        {
            RestartDelays = [TimeSpan.FromMilliseconds(10), TimeSpan.FromMilliseconds(10)],
        }, new NoLog());
        host.Start(4711, "t");
        await Until(() => host.Starts == 3 && host.ProcessId is null && host.RecentOutput.Count == 6, seconds: 20);
        await Task.Delay(100);
        Assert.Equal((3, PluginHostProcess.Crashed), (host.Starts, host.Problem));
        Assert.Contains("port 4711", host.RecentOutput);
        Assert.Contains(new string('x', 1000), host.RecentOutput);
    }

    [Fact]
    public async Task WhatIsMissingIsNamed()
    {
        await using var noHost = new PluginHostProcess(new PluginHostProcess.Options("node", null), new NoLog());
        noHost.Start(1, "t");
        Assert.Equal(PluginHostProcess.HostMissing, noHost.Problem);
        await using var noNode = new PluginHostProcess(new PluginHostProcess.Options(null, "x.js"), new NoLog());
        noNode.Start(1, "t");
        Assert.Equal(PluginHostProcess.NodeMissing, noNode.Problem);
    }
}
