using DeckPult.Core.Actions;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using DeckPult.Tests.Link;
using Xunit;

namespace DeckPult.Tests.Actions;

public sealed class WidgetTests : IDisposable
{
    private const string Dev = "dp-112233445566";
    private readonly string _dir = Path.Combine(Path.GetTempPath(), $"dp-widgets-{Guid.NewGuid():N}");
    private readonly FakeActionLinks _links = new();
    private readonly FakeExecutor _exec = new();
    private readonly FakeTimeProvider _time = new();
    private readonly ActionEngine _engine;

    public WidgetTests()
    {
        Directory.CreateDirectory(_dir);
        Connect(Dev);
        _engine = new ActionEngine(new HostActionStore(_dir), _links, _exec, time: _time) { MutedText = "Stumm" };
    }

    public void Dispose()
    {
        _engine.Dispose();
        Directory.Delete(_dir, true);
    }

    private void Connect(string id, bool mismatch = false) =>
        _links.DeckList.Add(new DeckSnapshot(id, new Hello { DeviceId = id }, LinkKind.Usb, [LinkKind.Usb], mismatch));

    private void Bind(params (string Key, HostAction Action)[] bindings) =>
        _engine.SaveConfig(Dev, new HostActionsConfig(bindings.ToDictionary(b => b.Key, b => b.Action)));

    private List<(string Key, string Text, float? Progress)> Tiles()
    {
        lock (_links.Sent)
        {
            var tiles = _links.Sent.Select(s => s.Body.TileUpdate)
                .Select(t => (t.KeyId, t.ValueText, t.HasProgress ? t.Progress : (float?)null)).ToList();
            _links.Sent.Clear();
            return tiles;
        }
    }

    [Fact]
    public async Task ValuesAreSentWhenTheyChange()
    {
        Bind(("home/cpu", new HostAction("widget", Source: "cpu", IntervalSec: 5)),
            ("home/clock", new HostAction("widget", Source: "clock", IntervalSec: 5)));
        await _engine.PollWidgetsAsync();
        var tiles = Tiles();
        Assert.Equal(2, tiles.Count);
        Assert.Contains(("cpu", "26%", 0.256f), tiles);
        Assert.Contains(("clock", _time.GetLocalNow().ToString("HH:mm", System.Globalization.CultureInfo.InvariantCulture), null), tiles);

        // Not due yet, then due but unchanged.
        _exec.Load = 0.5;
        await _engine.PollWidgetsAsync();
        Assert.Empty(Tiles());
        _time.Advance(TimeSpan.FromSeconds(5));
        await _engine.PollWidgetsAsync();
        Assert.Contains(("cpu", "50%", 0.5f), Tiles());
        _time.Advance(TimeSpan.FromSeconds(5));
        await _engine.PollWidgetsAsync();
        Assert.DoesNotContain(Tiles(), t => t.Key == "cpu");

        // Pressing the tile reads it at once; an unknown value leaves the tile alone.
        Assert.True((await _engine.RunBindingAsync(Dev, "home", "cpu")).Ok);
        Assert.Equal([("cpu", "50%", 0.5f)], Tiles());
        _exec.Load = null;
        Assert.True((await _engine.RunBindingAsync(Dev, "home", "cpu")).Ok);
        Assert.Empty(Tiles());
    }

    [Fact]
    public async Task ACommandWidgetNeedsApprovalAndShowsItsFirstLine()
    {
        _exec.Output = _ => Task.FromResult("\r\n  Температура в комнате 21 °C \r\nsecond\r\n");
        Bind(("home/s", new HostAction("widget", Source: "shell", Command: "temp", WorkingDir: @"C:\work")));
        await _engine.PollWidgetsAsync(force: true);
        Assert.Empty(Tiles());
        Assert.Empty(_exec.Calls);

        _engine.ApproveCommand("temp", @"C:\work");
        await _engine.PollWidgetsAsync(force: true);
        Assert.Equal([@"read:temp|C:\work"], _exec.Calls);
        var text = Assert.Single(Tiles()).Text;
        Assert.Equal("Температура в ко", text); // 31 bytes at most, cut between letters
        Assert.True(Utf8Text.ByteCount(text) <= 31);

        _exec.Output = _ => throw new InvalidOperationException("exit code 1");
        await _engine.PollWidgetsAsync(force: true);
        Assert.Empty(Tiles());
    }

    [Fact]
    public async Task ASlowWidgetIsReadOnceAndHoldsUpNoOther()
    {
        var slow = new TaskCompletionSource<string>(TaskCreationOptions.RunContinuationsAsynchronously);
        _exec.Output = _ => slow.Task;
        _engine.ApproveCommand("slow");
        Bind(("home/s", new HostAction("widget", Source: "shell", Command: "slow")), ("home/m", new HostAction("widget", Source: "memory")));
        var first = _engine.PollWidgetsAsync(force: true);
        await _engine.PollWidgetsAsync(force: true); // skips the one being read
        await WaitForTile(); // the memory
        Assert.False(first.IsCompleted);
        Assert.Single(_exec.Calls);

        // Bound to something else meanwhile: the late value is not shown.
        Bind(("home/s", new HostAction("switchPage", PageId: "dev")));
        slow.SetResult("late");
        await first;
        Assert.Empty(Tiles());
    }

    [Fact]
    public async Task TheDialChangesTheVolumeAndMutes()
    {
        Bind(("home/v", new HostAction("encoder", Mode: "volume")), ("home/w", new HostAction("widget", Source: "volume")));
        Assert.True((await _engine.HandleEncoderAsync(Dev, "home", "v", 2, false)).Ok);
        Assert.Equal([("v", "50%", 0.5f)], Tiles());
        Assert.True((await _engine.HandleEncoderAsync(Dev, "home", "v", 0, true)).Ok);
        Assert.Equal([("v", "Stumm", 0f)], Tiles());
        await _engine.PollWidgetsAsync(force: true);
        Assert.Equal([("w", "Stumm", 0f)], Tiles());
        // A key press on either is a tap: mute off again. Turning ends mute too.
        Assert.True((await _engine.RunBindingAsync(Dev, "home", "w")).Ok);
        Assert.Equal([("w", "50%", 0.5f)], Tiles());
        Assert.True((await _engine.RunBindingAsync(Dev, "home", "v")).Ok);
        Assert.True(_exec.Volume!.Value.Muted);
        Assert.True((await _engine.HandleEncoderAsync(Dev, "home", "v", -20, false)).Ok);
        Assert.Equal(("v", "0%", 0f), Tiles()[^1]);
        Assert.False(_exec.Volume!.Value.Muted);

        _exec.Volume = null; // no output
        Assert.Equal("execution_failed", (await _engine.HandleEncoderAsync(Dev, "home", "v", 1, false)).ErrorCode);
        Assert.Empty(Tiles());
    }

    [Fact]
    public async Task QuickTurnsEndOnTheLastValue()
    {
        Bind(("home/v", new HostAction("encoder", Mode: "volume")));
        await Task.WhenAll(Enumerable.Range(0, 10).Select(_ => _engine.HandleEncoderAsync(Dev, "home", "v", 1, false)));
        Assert.Equal(["45%", "50%", "55%", "60%", "65%", "70%", "75%", "80%", "85%", "90%"], Tiles().Select(t => t.Text));
    }

    [Fact]
    public async Task ADeckWithANewLayoutGetsItsValuesAgain()
    {
        Connect("dp-aabbccddeeff", mismatch: true);
        Bind(("home/cpu", new HostAction("widget", Source: "cpu", IntervalSec: 3600)));
        _engine.SaveConfig("dp-aabbccddeeff", _engine.GetConfig(Dev));
        _engine.Start();
        await WaitForTile();
        _links.Emit(Dev, new Envelope { LayoutState = new LayoutState() });
        await WaitForTile();
        // The loop reads on by itself.
        _exec.Load = 0.75;
        _time.Advance(TimeSpan.FromSeconds(3600));
        await WaitForTile();
    }

    private async Task WaitForTile()
    {
        for (var i = 0; i < 500; i++)
        {
            lock (_links.Sent)
            {
                if (_links.Sent.Count > 0)
                {
                    Assert.All(_links.Sent, s => Assert.Equal(Dev, s.DeviceId));
                    _links.Sent.Clear();
                    return;
                }
            }
            await Task.Delay(10);
        }
        Assert.Fail("no tile was sent");
    }

    [Fact]
    public void CpuIsTheBusyShareBetweenTwoReadings()
    {
        CpuTimes? times = new CpuTimes(1000, 2000);
        var meter = new CpuMeter(() => times, _time);
        _time.Advance(TimeSpan.FromSeconds(5));
        times = new CpuTimes(1750, 3000);
        Assert.Equal(0.25, meter.Read()!.Value, 6);
        times = new CpuTimes(1750, 3001); // a second tile right after
        Assert.Equal(0.25, meter.Read()!.Value, 6);
        _time.Advance(TimeSpan.FromSeconds(5));
        times = new CpuTimes(1750, 4000);
        Assert.Equal(1, meter.Read()!.Value, 6);
        _time.Advance(TimeSpan.FromSeconds(5));
        times = null;
        Assert.Null(meter.Read());
    }
}
