using DeckPult.Core.Actions;
using DeckPult.Core.Link;
using DeckPult.Protocol;

namespace DeckPult.Tests.Actions;

internal sealed class FakeExecutor : IHostActionExecutor
{
    public List<string> Calls { get; } = [];
    public HashSet<string> NeedApproval { get; } = [];
    public bool Fail { get; set; }
    public bool AppNeedsApproval(string app) => NeedApproval.Contains(app);
    public Task OpenAppAsync(string app, CancellationToken ct = default)
    {
        if (Fail) throw new InvalidOperationException("cannot open");
        Calls.Add($"app:{app}");
        return Task.CompletedTask;
    }
    public Task OpenUrlAsync(Uri url, CancellationToken ct = default) { Calls.Add($"url:{url}"); return Task.CompletedTask; }
    public Task RunShellAsync(string command, string? workingDir, CancellationToken ct = default)
    {
        Calls.Add($"shell:{command}|{workingDir ?? ""}");
        return Task.CompletedTask;
    }

    public VolumeLevel? Volume { get; set; } = new VolumeLevel(40, false);
    public bool Broken { get; set; }
    public double? Load { get; set; } = 0.256;
    public Func<string, Task<string>> Output { get; set; } = _ => Task.FromResult("");

    public Task<string> RunShellOutputAsync(string command, string? workingDir, CancellationToken ct = default)
    {
        lock (Calls) Calls.Add($"read:{command}|{workingDir ?? ""}");
        return Output(command);
    }

    public VolumeLevel? ReadVolume() => Volume;

    public VolumeLevel? ChangeVolume(int percentPoints) => Broken ? throw new InvalidOperationException("broken") :
        Volume = Volume is { } v ? new VolumeLevel(Math.Clamp(v.Percent + percentPoints, 0, 100), false) : null;

    public VolumeLevel? ToggleMute() => Volume = Volume is { } v ? v with { Muted = !v.Muted } : null;

    public double? ReadLoad(string source) => Load;

    public Dictionary<string, PlayerState> Players { get; set; } = [];
    public int Locks { get; private set; }
    public IReadOnlyDictionary<string, PlayerState> ReadPlayers() => Players;
    public void LockScreen() => Locks++;
}

internal sealed class FakeActionLinks : IDeckLinks
{
    public event Action? Changed;
    public void RaiseChanged() => Changed?.Invoke();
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
        lock (Sent) Sent.Add((deviceId, body));
        return Task.FromResult(new SentMessage(SendResult.Sent, LinkKind.Usb, default, 1));
    }

    public void Emit(string deviceId, Envelope env) =>
        MessageReceived?.Invoke(new DeckMessage(deviceId, LinkKind.Usb, env));
}
