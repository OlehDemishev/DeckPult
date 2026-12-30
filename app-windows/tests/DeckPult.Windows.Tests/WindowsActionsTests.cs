using DeckPult.Core.Actions;
using DeckPult.Core.Link;

namespace DeckPult.Windows.Tests;

public sealed class WindowsActionsTests
{
    private sealed class Log : ILinkLog
    {
        public void Write(LogLevel level, string message) => Console.WriteLine($"{level}: {message}");
    }

    [Fact]
    public async Task CommandsRunInCmdAndTheirOutputIsReadable()
    {
        if (!OperatingSystem.IsWindows()) return;
        var actions = new WindowsActions(new Log());
        Assert.Equal("\"a b\" & c", (await actions.RunShellOutputAsync("echo \"a b\" ^& c", null)).Trim());
        foreach (var (command, expected) in new[]
        {
            ("echo \"a=1&b=2\"", "\"a=1&b=2\""), ("echo hi! %OS% ^^ 100%", "hi! Windows_NT ^ 100%"), ("echo x|findstr x", "x"),
        })
            Assert.Equal(expected, (await actions.RunShellOutputAsync(command, null)).Trim());
        // No code page of a console has all of these.
        Assert.Equal("Grüße, Київ і їжак", (await actions.RunShellOutputAsync("echo Grüße, Київ і їжак", null)).Trim());
        Assert.Equal(Path.GetTempPath().TrimEnd('\\'), (await actions.RunShellOutputAsync("cd", Path.GetTempPath())).Trim(), ignoreCase: true);
        await Assert.ThrowsAsync<InvalidOperationException>(() => actions.RunShellOutputAsync("exit 3", null));
    }

    [Fact]
    public async Task LoadsAreShares()
    {
        if (!OperatingSystem.IsWindows()) return;
        var actions = new WindowsActions(new Log());
        await Task.Delay(700);
        Assert.InRange(actions.ReadLoad("cpu")!.Value, 0, 1);
        Assert.InRange(actions.ReadLoad("memory")!.Value, 0.01, 1);
        Assert.Null(actions.ReadLoad("disk"));
    }

    /// <summary>A computer without an output (as CI's may be) answers null; one with an output ends as it was.</summary>
    [Fact]
    public void VolumeFollowsAndIsPutBack()
    {
        if (!OperatingSystem.IsWindows()) return;
        var volume = new WindowsVolume(new Log());
        if (volume.Read() is not { } before)
        {
            Assert.Null(volume.Change(5));
            Assert.Null(volume.ToggleMute());
            return;
        }
        try
        {
            Assert.Equal(!before.Muted, volume.ToggleMute()!.Value.Muted);
            Assert.Equal(!before.Muted, volume.Read()!.Value.Muted);
            var step = before.Percent >= 50 ? -10 : 10;
            Assert.Equal(new VolumeLevel(before.Percent + step, false), volume.Change(step));
            Assert.InRange(volume.Read()!.Value.Percent, before.Percent + step - 1, before.Percent + step + 1);
        }
        finally
        {
            volume.Change(before.Percent - volume.Read()!.Value.Percent);
            if (before.Muted) volume.ToggleMute();
        }
    }

    /// <summary>Nothing plays on CI; this shows that Windows can be asked.</summary>
    [Fact]
    public void PlayersCanBeRead()
    {
        if (!OperatingSystem.IsWindows()) return;
        Assert.DoesNotContain(PlayerState.Playing, new WindowsMedia(new Log()).Read().Values);
    }
}
