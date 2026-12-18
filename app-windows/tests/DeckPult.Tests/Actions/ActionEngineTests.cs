using DeckPult.Core.Actions;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using Xunit;

namespace DeckPult.Tests.Actions;

public sealed class ActionEngineTests
{
    private sealed class FakeExecutor : IHostActionExecutor
    {
        public List<string> Calls { get; } = [];
        public Task OpenAppAsync(string app, CancellationToken ct = default) { Calls.Add($"app:{app}"); return Task.CompletedTask; }
        public Task OpenUrlAsync(Uri url, CancellationToken ct = default) { Calls.Add($"url:{url}"); return Task.CompletedTask; }
        public Task RunShellAsync(string command, string? workingDir, CancellationToken ct = default)
        {
            Calls.Add($"shell:{command}|{workingDir ?? ""}");
            return Task.CompletedTask;
        }
    }

    private sealed class FakeLinks : IDeckLinks
    {
        public event Action? Changed { add { } remove { } }
        public event Action<DeckMessage>? MessageReceived;
        public event Action<DeckAck>? AckReceived { add { } remove { } }
        public event Action<string>? SessionStarted { add { } remove { } }

        public List<DeckSnapshot> DeckList { get; } = [];
        public List<(string DeviceId, Envelope Body)> Sent { get; } = [];
        public IReadOnlyList<DeckSnapshot> Decks => DeckList;
        public DeckSnapshot? Find(string deviceId) => DeckList.FirstOrDefault(d => d.DeviceId == deviceId);

        public Task<SentMessage> SendTrackedAsync(string deviceId, Envelope body, LinkToken? only = null,
            CancellationToken cancellationToken = default)
        {
            Sent.Add((deviceId, body));
            return Task.FromResult(new SentMessage(SendResult.Sent, LinkKind.Usb, default, 1));
        }

        public void Emit(string deviceId, Envelope env) =>
            MessageReceived?.Invoke(new DeckMessage(deviceId, LinkKind.Usb, env));
    }

    [Fact]
    public async Task OpenAppSwitchesPageAndShellRequiresAllowlist()
    {
        var dir = Path.Combine(Path.GetTempPath(), $"dp-actions-{Guid.NewGuid():N}");
        Directory.CreateDirectory(dir);
        try
        {
            const string dev = "dp-112233445566";
            var links = new FakeLinks();
            links.DeckList.Add(new DeckSnapshot(dev, new Hello { DeviceId = dev }, LinkKind.Usb, [LinkKind.Usb], false));
            var exec = new FakeExecutor();
            var delays = new List<uint>();
            using var engine = new ActionEngine(new HostActionStore(dir), links, exec, ms => { delays.Add(ms); return Task.CompletedTask; });

            var cfg = new HostActionsConfig(
                bindings: new()
                {
                    ["home/k1"] = new HostAction("openApp", App: "Claude", SwitchPageId: "claude"),
                    ["home/k2"] = new HostAction("shell", Command: "echo hi", SwitchPageId: "dev"),
                    ["home/k3"] = new HostAction("multi", Steps: [
                        new HostStep("openApp", App: "Code"),
                        new HostStep("delay", Ms: 200),
                        new HostStep("switchPage", PageId: "dev"),
                    ]),
                },
                appRules: [new AppRule("r1", "Claude.exe", "claude", "Claude", true)],
                autoSwitchEnabled: true);
            engine.SaveConfig(dev, cfg);

            // 1. Round-trip persistence on disk.
            var reloaded = new HostActionStore(dir).LoadAll();
            Assert.True(reloaded.ContainsKey(dev));
            Assert.Equal("Claude", reloaded[dev].Bindings["home/k1"].App);

            // 2. OpenApp + switchPage.
            var r1 = await engine.RunBindingAsync(dev, "home", "k1");
            Assert.True(r1.Ok);
            Assert.Equal(["app:Claude"], exec.Calls);
            Assert.Single(links.Sent);
            Assert.Equal("claude", links.Sent[0].Body.ActivePage.PageId);

            // 3. Unapproved shell command is blocked (D-034).
            var r2 = await engine.RunBindingAsync(dev, "home", "k2");
            Assert.False(r2.Ok);
            Assert.Equal("not_approved", r2.ErrorCode);

            // 4. Approve exact command -> executes.
            var hash = engine.ApproveCommand("echo hi");
            Assert.True(CommandAllowlist.IsValidHash(hash));
            var r3 = await engine.RunBindingAsync(dev, "home", "k2");
            Assert.True(r3.Ok);
            Assert.Equal("shell:echo hi|", exec.Calls[^1]);

            // 5. Revoke -> blocked again.
            engine.RevokeHash(hash);
            Assert.Equal("not_approved", (await engine.RunBindingAsync(dev, "home", "k2")).ErrorCode);

            // 6. Multi-action runs steps with delay.
            var r4 = await engine.RunBindingAsync(dev, "home", "k3");
            Assert.True(r4.Ok);
            Assert.Equal([200u], delays);
            Assert.Equal("dev", links.Sent[^1].Body.ActivePage.PageId);

            // 7. Auto-switch on active app.
            links.Sent.Clear();
            engine.HandleActiveAppChanged("Claude.exe", "Claude");
            Assert.Single(links.Sent);
            Assert.Equal("claude", links.Sent[0].Body.ActivePage.PageId);
            engine.HandleActiveAppChanged("Claude.exe", "Claude");
            Assert.Single(links.Sent); // no duplicate spam
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }
}
