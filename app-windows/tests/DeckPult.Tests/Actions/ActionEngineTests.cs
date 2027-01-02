using DeckPult.Core.Actions;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using Xunit;

namespace DeckPult.Tests.Actions;

public sealed class ActionEngineTests
{
    [Fact]
    public async Task ApplicationOutsideTheUsualFoldersNeedsApproval()
    {
        var dir = Path.Combine(Path.GetTempPath(), $"dp-actions-{Guid.NewGuid():N}");
        Directory.CreateDirectory(dir);
        try
        {
            const string dev = "dp-112233445566";
            const string tool = "/tmp/Tool.exe";
            var links = new FakeActionLinks();
            var exec = new FakeExecutor();
            exec.NeedApproval.Add(tool);
            using var engine = new ActionEngine(new HostActionStore(dir), links, exec, _ => Task.CompletedTask);
            engine.SaveConfig(dev, new HostActionsConfig(
                bindings: new()
                {
                    ["home/k1"] = new HostAction("openApp", App: tool, SwitchPageId: "tools"),
                    ["home/k2"] = new HostAction("multi", Steps: [new HostStep("openApp", App: tool), new HostStep("switchPage", PageId: "tools")]),
                    ["home/k3"] = new HostAction("toggle", OnSteps: [new HostStep("openApp", App: tool)], OffSteps: []),
                },
                appRules: [],
                autoSwitchEnabled: false));

            Assert.Equal((true, false), engine.AppApproval(tool));
            foreach (var key in new[] { "k1", "k2", "k3" })
                Assert.Equal("not_approved", (await engine.RunBindingAsync(dev, "home", key)).ErrorCode);
            Assert.Empty(exec.Calls);
            Assert.Empty(links.Sent); // no page switch, no toggle state either

            engine.SetAppApproved(tool, true);
            Assert.Equal((true, true), engine.AppApproval(tool));
            // Kept on disk, next to the approved commands and never mistaken for one.
            Assert.Equal(["136d7c860656bc97f043adbdc1985129b056fe35ad38dd165029b1d95aa0c402"], new HostActionStore(dir).LoadAllowlist().Hashes);
            Assert.False(new HostActionStore(dir).LoadAllowlist().IsApproved(tool));
            Assert.True((await engine.RunBindingAsync(dev, "home", "k1")).Ok);
            Assert.Equal([$"app:{tool}"], exec.Calls);
            Assert.Equal("tools", links.Sent[^1].Body.ActivePage.PageId);

            engine.SetAppApproved(tool, false);
            Assert.Equal("not_approved", (await engine.RunBindingAsync(dev, "home", "k1")).ErrorCode);

            // A step that fails is an answer, never an exception, and the toggle stays as it was.
            engine.SetAppApproved(tool, true);
            exec.Fail = true;
            links.Sent.Clear();
            Assert.Equal("execution_failed", (await engine.RunBindingAsync(dev, "home", "k3")).ErrorCode);
            Assert.Empty(links.Sent);
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public async Task OpenAppSwitchesPageAndShellRequiresAllowlist()
    {
        var dir = Path.Combine(Path.GetTempPath(), $"dp-actions-{Guid.NewGuid():N}");
        Directory.CreateDirectory(dir);
        try
        {
            const string dev = "dp-112233445566";
            var links = new FakeActionLinks();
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

    [Fact]
    public void WhetherPagesFollowTheAppIsKeptWithTheRules()
    {
        var dir = Directory.CreateTempSubdirectory("deckpult-follow").FullName;
        try
        {
            using (var engine = new ActionEngine(new HostActionStore(dir), new FakeActionLinks(), new FakeExecutor()))
            {
                engine.SaveConfig("dp-a1b2c3d4e5f6", new HostActionsConfig(appRules: [new AppRule("r", "Code.exe", "dev")]));
                engine.SetFollowsApps("dp-a1b2c3d4e5f6", false);
            }
            var stored = new HostActionStore(dir).LoadAll()["dp-a1b2c3d4e5f6"];
            Assert.False(stored.AutoSwitchEnabled);
            Assert.Single(stored.AppRules);
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void RulesAreSwitchedAndRemovedAndApprovedCommandsAreListed()
    {
        var dir = Directory.CreateTempSubdirectory("deckpult-rules").FullName;
        try
        {
            const string id = "dp-a1b2c3d4e5f6";
            using var engine = new ActionEngine(new HostActionStore(dir), new FakeActionLinks(), new FakeExecutor());
            engine.SaveConfig(id, new HostActionsConfig(
                new() { ["home/k1"] = new HostAction("shell", Command: "build") },
                [new AppRule("a", "Code.exe", "dev"), new AppRule("b", "notepad.exe", "text")]));
            engine.ChangeRule(id, "a", false);
            engine.ChangeRule(id, "b", null);
            var rule = Assert.Single(engine.GetConfig(id).AppRules);
            Assert.False(rule.Enabled);

            engine.ApproveCommand("build");
            engine.ApproveCommand("gone");
            var (shown, others) = engine.ApprovedCommands([(id, "Desk")]);
            Assert.Equal(("build", "Desk · home/k1"), (Assert.Single(shown).Command, shown[0].Place));
            Assert.Equal(1, others);
            engine.RevokeHash(shown[0].Hash);
            Assert.Empty(engine.ApprovedCommands([(id, "Desk")]).Shown);
        }
        finally
        {
            Directory.Delete(dir, true);
        }
    }
}
