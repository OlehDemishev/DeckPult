namespace DeckPult.Core.Actions;

/// <summary>Processor time since the computer started, over all cores. <paramref name="Total"/> includes <paramref name="Idle"/>.</summary>
public readonly record struct CpuTimes(long Idle, long Total);

/// <summary>
/// The busy share of processor time between two readings. Several tiles share one meter: a reading soon after the last
/// one returns the same value instead of a jumpy one over a few milliseconds.
/// </summary>
public sealed class CpuMeter
{
    private static readonly TimeSpan MinSpan = TimeSpan.FromMilliseconds(500);

    private readonly Func<CpuTimes?> _read;
    private readonly TimeProvider _time;
    private readonly object _gate = new();
    private CpuTimes? _last;
    private long _lastAt;
    private double? _value;

    public CpuMeter(Func<CpuTimes?> read, TimeProvider time)
    {
        _read = read;
        _time = time;
        _last = read();
        _lastAt = time.GetTimestamp();
    }

    public double? Read()
    {
        lock (_gate)
        {
            if (_value is not null && _time.GetElapsedTime(_lastAt) < MinSpan) return _value;
            if (_read() is not { } now) return null;
            if (_last is { } last && now.Total > last.Total)
                _value = Math.Clamp(1 - (double)(now.Idle - last.Idle) / (now.Total - last.Total), 0, 1);
            _last = now;
            _lastAt = _time.GetTimestamp();
            return _value;
        }
    }
}
