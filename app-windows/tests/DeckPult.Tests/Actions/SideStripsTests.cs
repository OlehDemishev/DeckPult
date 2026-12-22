using DeckPult.Core.Actions;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using DeckPult.Tests.Link;
using Xunit;

namespace DeckPult.Tests.Actions;

public sealed class SideStripsTests : IDisposable
{
    private const string Dev = "dp-112233445566";
    private readonly string _dir = Path.Combine(Path.GetTempPath(), $"dp-side-{Guid.NewGuid():N}");
    private readonly FakeActionLinks _links = new();
    private readonly FakeExecutor _exec = new();
    private readonly FakeTimeProvider _time = new();
    private readonly ActionEngine _engine;

    public SideStripsTests()
    {
        Directory.CreateDirectory(_dir);
        Connect(Dev);
        _engine = new ActionEngine(new HostActionStore(_dir), _links, _exec, time: _time);
    }

    public void Dispose()
    {
        _engine.Dispose();
        Directory.Delete(_dir, true);
    }

    private void Connect(string id) => _links.DeckList.Add(new DeckSnapshot(id, new Hello { DeviceId = id }, LinkKind.Usb, [LinkKind.Usb], false));

    private TileUpdate? Last(string key, string deck = Dev)
    {
        lock (_links.Sent)
            return _links.Sent.Where(s => s.DeviceId == deck).Select(s => s.Body.TileUpdate).LastOrDefault(t => t.PageId == "@side" && t.KeyId == key);
    }

    private int Count()
    {
        lock (_links.Sent) return _links.Sent.Count;
    }

    private static async Task Until(Func<bool> condition)
    {
        for (var i = 0; i < 500 && !condition(); i++) await Task.Delay(10);
        Assert.True(condition());
    }

    private void Turn(int delta, bool pressed = false) => _links.Emit(Dev,
        new Envelope { EncoderEvent = new EncoderEvent { PageId = "@side", EncoderId = "volume", Delta = delta, Pressed = pressed } });

    private void Key(string key, PressType press) =>
        _links.Emit(Dev, new Envelope { KeyEvent = new KeyEvent { PageId = "@side", KeyId = key, Press = press } });

    [Fact]
    public async Task VolumeMuteLockAndMusicReachTheDeckAndBack()
    {
        // Asked for by a deck that has just told its layout.
        _engine.Start();
        _links.Emit(Dev, new Envelope { LayoutState = new LayoutState() });
        await Until(() => Last("volume")?.Progress == 0.4f && Last("media") is { HasValueText: true, ValueText: "", HasToggleState: true, ToggleState: false });

        Turn(1); // percent points, not the dial's steps
        await Until(() => Last("volume")?.Progress == 0.41f);
        Turn(0, pressed: true);
        await Until(() => Last("volume")?.ToggleState == true);

        // The deck shows its own level at once, so a refused turn is corrected.
        _exec.Broken = true;
        var before = Count();
        Turn(-10);
        await Until(() => Count() >= before + 2);
        Assert.Equal(0.41f, Last("volume")!.Progress);

        foreach (var press in new[] { PressType.Down, PressType.Up }) Key("lock", press);
        await Until(() => _exec.Locks == 1);
        Key("play", PressType.Down);
        Assert.Equal(1, _exec.Locks);
    }

    [Fact]
    public async Task ChangesMadeElsewhereAreSentOnceAndToEveryDeck()
    {
        Connect("dp-aabbccddeeff");
        await _engine.PollSideAsync();
        Assert.Equal(4, Count());
        await _engine.PollSideAsync();
        Assert.Equal(4, Count());
        _exec.Volume = null; // the output is gone
        _exec.Players = new() { ["Spotify.exe"] = PlayerState.Playing };
        await _engine.PollSideAsync();
        Assert.Equal(8, Count());
        foreach (var deck in new[] { Dev, "dp-aabbccddeeff" })
        {
            Assert.Equal(-1, Last("volume", deck)!.Progress);
            Assert.Equal("playing", Last("media", deck)!.ValueText);
        }
        _links.DeckList.Clear();
        _exec.Volume = new VolumeLevel(10, false);
        await _engine.PollSideAsync(); // nobody to tell
        Assert.Equal(8, Count());
    }

    [Fact]
    public void APauseKeepsTheMusicKeysForAWhile()
    {
        var tracker = new MediaTracker();
        var t = _time.GetUtcNow();
        string At(int seconds, params (string, PlayerState)[] players) =>
            tracker.Update(players.ToDictionary(p => p.Item1, p => p.Item2), t.AddSeconds(seconds));

        Assert.Equal("", At(0, ("a", PlayerState.Paused))); // since who knows when
        Assert.Equal("playing", At(1, ("a", PlayerState.Playing), ("b", PlayerState.Paused)));
        Assert.Equal("paused", At(10, ("a", PlayerState.Paused)));
        Assert.Equal("paused", At(309, ("a", PlayerState.Paused)));
        Assert.Equal("", At(310, ("a", PlayerState.Paused)));
        Assert.Equal("playing", At(400, ("a", PlayerState.Playing)));
        Assert.Equal("", At(401)); // closed
        Assert.Equal("playing", At(402, ("a", PlayerState.Playing)));
        Assert.Equal("", At(403, ("a", PlayerState.Other))); // stopped
    }
}
