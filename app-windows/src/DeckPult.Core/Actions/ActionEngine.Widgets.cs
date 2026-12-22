using System.Globalization;
using DeckPult.Core.Link;
using DeckPult.Protocol;

namespace DeckPult.Core.Actions;

/// <summary>Live values: widget tiles (clock, CPU, memory, volume, the output of an approved command) and the volume dial.</summary>
public sealed partial class ActionEngine
{
    /// <summary>One step of the dial, as on the Mac.</summary>
    private const int VolumeStepPercent = 5;

    /// <summary>TileUpdate.value_text on the deck, without its NUL.</summary>
    private const int MaxValueTextBytes = 31;

    private static readonly TimeSpan PollEvery = TimeSpan.FromSeconds(1);

    private readonly TimeProvider _time;
    private readonly CancellationTokenSource _stopped = new();
    private readonly Dictionary<string, WidgetReading> _widgetValues = new(StringComparer.Ordinal);
    private readonly Dictionary<string, long> _widgetReadAt = new(StringComparer.Ordinal);
    /// <summary>Widgets whose value is being read. None is read twice at the same time.</summary>
    private readonly HashSet<string> _widgetsInFlight = new(StringComparer.Ordinal);
    /// <summary>Volume changes one after the other, so that the tile ends on the last one.</summary>
    private readonly SemaphoreSlim _volumeTurn = new(1, 1);
    private volatile bool _started;

    private sealed record WidgetReading(string Text, float? Progress);

    /// <summary>What a volume tile shows while the sound is off, in the app's language.</summary>
    public string MutedText { get; init; } = "Muted";

    /// <summary>Starts sending live values. Without it, keys work and widgets stay empty.</summary>
    public void Start()
    {
        if (_started) return;
        _started = true;
        _ = PollLoopAsync();
    }

    private async Task PollLoopAsync()
    {
        using var timer = new PeriodicTimer(PollEvery, _time);
        try
        {
            do
            {
                // Not awaited: one slow widget must not hold up the others' next round.
                _ = PollWidgetsAsync();
                _ = PollSideAsync();
            }
            while (await timer.WaitForNextTickAsync(_stopped.Token).ConfigureAwait(false));
        }
        catch (OperationCanceledException)
        {
            // Disposed.
        }
    }

    /// <summary>
    /// Reads the widgets that are due on connected decks, side by side, and sends each value that changed. With
    /// <paramref name="force"/> all of them, changed or not. Returns when the last one is done.
    /// </summary>
    public Task PollWidgetsAsync(bool force = false)
    {
        var now = _time.GetTimestamp();
        var due = new List<(string DeviceId, string PageId, string KeyId, HostAction Action)>();
        var decks = _links.Decks;
        lock (_gate)
        {
            foreach (var deck in decks)
            {
                if (deck.VersionMismatch || !_configs.TryGetValue(deck.DeviceId, out var config)) continue;
                foreach (var (binding, action) in config.Bindings)
                {
                    if (action.Kind != "widget") continue;
                    var key = $"{deck.DeviceId}/{binding}";
                    // Half a poll of tolerance: a timer that comes a little early must not cost a whole round.
                    if (!force && _widgetReadAt.TryGetValue(key, out var last)
                        && _time.GetElapsedTime(last, now) < TimeSpan.FromSeconds(action.IntervalSec) - PollEvery / 2) continue;
                    _widgetReadAt[key] = now;
                    var slash = binding.IndexOf('/');
                    due.Add((deck.DeviceId, binding[..slash], binding[(slash + 1)..], action));
                }
            }
        }
        return Task.WhenAll(due.Select(w => RefreshWidgetAsync(w.DeviceId, w.PageId, w.KeyId, w.Action, force)));
    }

    /// <summary>Never throws: a value that cannot be read leaves the tile as it is.</summary>
    private async Task RefreshWidgetAsync(string deviceId, string pageId, string keyId, HostAction action, bool force)
    {
        var binding = HostActionsConfig.BindingKey(pageId, keyId);
        var key = $"{deviceId}/{binding}";
        lock (_gate)
        {
            if (!_widgetsInFlight.Add(key)) return;
        }
        try
        {
            // Off the caller's thread: it can be a link's, and reading may take its time.
            var reading = await Task.Run(() => ReadWidgetAsync(action), _stopped.Token).ConfigureAwait(false);
            if (reading is null) return;
            lock (_gate)
            {
                // The tile may show something else by now.
                if (!_configs.TryGetValue(deviceId, out var config) || !config.Bindings.TryGetValue(binding, out var current)
                    || !ReferenceEquals(current, action)) return;
                if (!force && _widgetValues.TryGetValue(key, out var shown) && shown == reading) return;
                _widgetValues[key] = reading;
            }
            await SendTileAsync(deviceId, pageId, keyId, reading).ConfigureAwait(false);
        }
        catch (Exception)
        {
            // The command failed or took too long, or the engine stopped.
        }
        finally
        {
            lock (_gate) _widgetsInFlight.Remove(key);
        }
    }

    private async Task<WidgetReading?> ReadWidgetAsync(HostAction action)
    {
        switch (action.Source)
        {
            case "clock":
                return new WidgetReading(_time.GetLocalNow().ToString("HH:mm", CultureInfo.InvariantCulture), null);
            case "volume":
                return _executor.ReadVolume() is { } level ? Reading(level) : null;
            case "cpu" or "memory":
                return _executor.ReadLoad(action.Source) is { } load
                    ? new WidgetReading($"{(int)Math.Round(Math.Clamp(load, 0, 1) * 100, MidpointRounding.AwayFromZero)}%", (float)Math.Clamp(load, 0, 1))
                    : null;
            case "shell":
            {
                if (string.IsNullOrWhiteSpace(action.Command)) return null;
                bool approved;
                lock (_gate) approved = _allowlist.IsApproved(action.Command, action.WorkingDir);
                if (!approved) return null;
                var output = await _executor.RunShellOutputAsync(action.Command,
                    action.WorkingDir.Length > 0 ? action.WorkingDir : null, _stopped.Token).ConfigureAwait(false);
                var line = output.Split(new[] { '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries).FirstOrDefault() ?? "";
                return new WidgetReading(Utf8Text.Truncate(line.Trim(), MaxValueTextBytes), null);
            }
            default:
                return null;
        }
    }

    private WidgetReading Reading(VolumeLevel level)
    {
        var percent = Math.Clamp(level.Percent, 0, 100);
        return level.Muted
            ? new WidgetReading(Utf8Text.Truncate(MutedText, MaxValueTextBytes), 0)
            : new WidgetReading($"{percent}%", percent / 100f);
    }

    private async Task<ActionRunResult> ChangeVolumeAsync(string deviceId, string pageId, string keyId, Func<VolumeLevel?> change)
    {
        await _volumeTurn.WaitAsync().ConfigureAwait(false);
        try
        {
            if (await Task.Run(change).ConfigureAwait(false) is not { } level) return new ActionRunResult(false, "execution_failed");
            var reading = Reading(level);
            lock (_gate) _widgetValues[$"{deviceId}/{HostActionsConfig.BindingKey(pageId, keyId)}"] = reading;
            await SendTileAsync(deviceId, pageId, keyId, reading).ConfigureAwait(false);
            return new ActionRunResult(true);
        }
        catch (Exception)
        {
            return new ActionRunResult(false, "execution_failed");
        }
        finally
        {
            _volumeTurn.Release();
        }
    }

    private Task SendTileAsync(string deviceId, string pageId, string keyId, WidgetReading reading)
    {
        var update = new TileUpdate { PageId = pageId, KeyId = keyId, ValueText = reading.Text };
        if (reading.Progress is { } progress) update.Progress = progress;
        return _links.SendTrackedAsync(deviceId, new Envelope { TileUpdate = update });
    }

    /// <summary>The deck's widgets are read and sent again. Call with the lock held.</summary>
    private void ForgetWidgets(string deviceId)
    {
        foreach (var key in _widgetValues.Keys.Where(k => k.StartsWith($"{deviceId}/", StringComparison.Ordinal)).ToList()) _widgetValues.Remove(key);
        foreach (var key in _widgetReadAt.Keys.Where(k => k.StartsWith($"{deviceId}/", StringComparison.Ordinal)).ToList()) _widgetReadAt.Remove(key);
    }
}
