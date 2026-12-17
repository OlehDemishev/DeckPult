using System.Threading.Channels;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using Google.Protobuf;

namespace DeckPult.Tests.Link;

/// <summary>A clock that moves only when told to. Timers fire in due order while <see cref="Advance"/> runs.</summary>
public sealed class FakeTimeProvider : TimeProvider
{
    private readonly object _gate = new();
    private readonly List<FakeTimer> _timers = [];
    private DateTimeOffset _now = new(2026, 12, 17, 10, 0, 0, TimeSpan.Zero);

    public override DateTimeOffset GetUtcNow()
    {
        lock (_gate) return _now;
    }

    public override long TimestampFrequency => TimeSpan.TicksPerSecond;
    public override long GetTimestamp() => GetUtcNow().UtcTicks;

    public override ITimer CreateTimer(TimerCallback callback, object? state, TimeSpan dueTime, TimeSpan period)
    {
        var timer = new FakeTimer(this, callback, state);
        lock (_gate) _timers.Add(timer);
        timer.Change(dueTime, period);
        return timer;
    }

    public void Advance(TimeSpan by)
    {
        DateTimeOffset target;
        lock (_gate) target = _now + by;
        while (true)
        {
            FakeTimer? next;
            lock (_gate)
            {
                next = _timers.Where(t => t.DueAt is { } due && due <= target).MinBy(t => t.DueAt);
                if (next is null)
                {
                    _now = target;
                    return;
                }
                _now = next.DueAt!.Value;
                next.DueAt = next.Period is { } p && p > TimeSpan.Zero ? _now + p : null;
            }
            next.Fire();
        }
    }

    private sealed class FakeTimer(FakeTimeProvider owner, TimerCallback callback, object? state) : ITimer
    {
        public DateTimeOffset? DueAt;
        public TimeSpan? Period;

        public void Fire() => callback(state);

        public bool Change(TimeSpan dueTime, TimeSpan period)
        {
            lock (owner._gate)
            {
                DueAt = dueTime == Timeout.InfiniteTimeSpan ? null : owner._now + dueTime;
                Period = period == Timeout.InfiniteTimeSpan ? null : period;
            }
            return true;
        }

        public void Dispose()
        {
            lock (owner._gate)
            {
                DueAt = null;
                owner._timers.Remove(this);
            }
        }

        public ValueTask DisposeAsync()
        {
            Dispose();
            return ValueTask.CompletedTask;
        }
    }
}

/// <summary>An <see cref="IEnvelopeChannel"/> whose other end is the test.</summary>
public sealed class MemoryChannel(LinkKind kind, string description = "mem") : IEnvelopeChannel
{
    private readonly Channel<byte[]> _toHost = Channel.CreateUnbounded<byte[]>();
    public readonly Channel<Envelope> Sent = Channel.CreateUnbounded<Envelope>();
    public bool FailWrites { get; set; }
    public bool Disposed { get; private set; }

    public LinkKind Kind => kind;
    public string Description => description;

    public void Deliver(Envelope envelope) => _toHost.Writer.TryWrite(envelope.ToByteArray());
    public void DeliverRaw(byte[] bytes) => _toHost.Writer.TryWrite(bytes);
    public void End() => _toHost.Writer.TryComplete();

    public async ValueTask<byte[]?> ReceiveAsync(CancellationToken cancellationToken)
    {
        try
        {
            return await _toHost.Reader.ReadAsync(cancellationToken);
        }
        catch (ChannelClosedException)
        {
            return null;
        }
    }

    public ValueTask SendAsync(ReadOnlyMemory<byte> envelope, CancellationToken cancellationToken)
    {
        if (FailWrites || Disposed) throw new IOException("gone");
        Sent.Writer.TryWrite(Envelope.Parser.ParseFrom(envelope.Span));
        return ValueTask.CompletedTask;
    }

    public ValueTask DisposeAsync()
    {
        Disposed = true;
        _toHost.Writer.TryComplete();
        return ValueTask.CompletedTask;
    }

    public async Task<Envelope> NextSentAsync(int timeoutMs = 5000)
    {
        using var cts = new CancellationTokenSource(timeoutMs);
        return await Sent.Reader.ReadAsync(cts.Token);
    }

    public List<Envelope> DrainSent()
    {
        var list = new List<Envelope>();
        while (Sent.Reader.TryRead(out var e)) list.Add(e);
        return list;
    }
}

/// <summary>Two connected in-memory streams, like the two ends of a serial cable.</summary>
public static class DuplexStream
{
    public static (Stream A, Stream B) Create()
    {
        var aToB = Channel.CreateUnbounded<byte[]>();
        var bToA = Channel.CreateUnbounded<byte[]>();
        return (new End(bToA, aToB), new End(aToB, bToA));
    }

    private sealed class End(Channel<byte[]> inbound, Channel<byte[]> outbound) : Stream
    {
        private byte[] _pending = [];
        private int _offset;

        public override bool CanRead => true;
        public override bool CanWrite => true;
        public override bool CanSeek => false;
        public override long Length => throw new NotSupportedException();
        public override long Position { get => throw new NotSupportedException(); set => throw new NotSupportedException(); }

        public override async ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken cancellationToken = default)
        {
            if (_offset >= _pending.Length)
            {
                try
                {
                    _pending = await inbound.Reader.ReadAsync(cancellationToken);
                }
                catch (ChannelClosedException)
                {
                    return 0;
                }
                _offset = 0;
            }
            var count = Math.Min(buffer.Length, _pending.Length - _offset);
            _pending.AsMemory(_offset, count).CopyTo(buffer);
            _offset += count;
            return count;
        }

        public override Task<int> ReadAsync(byte[] buffer, int offset, int count, CancellationToken cancellationToken) =>
            ReadAsync(buffer.AsMemory(offset, count), cancellationToken).AsTask();

        public override ValueTask WriteAsync(ReadOnlyMemory<byte> buffer, CancellationToken cancellationToken = default)
        {
            if (!outbound.Writer.TryWrite(buffer.ToArray())) throw new IOException("closed");
            return ValueTask.CompletedTask;
        }

        public override void Write(byte[] buffer, int offset, int count) => WriteAsync(buffer.AsMemory(offset, count)).AsTask().Wait();
        public override int Read(byte[] buffer, int offset, int count) => ReadAsync(buffer, offset, count).GetAwaiter().GetResult();
        public override void Flush() { }
        public override long Seek(long offset, SeekOrigin origin) => throw new NotSupportedException();
        public override void SetLength(long value) => throw new NotSupportedException();

        protected override void Dispose(bool disposing)
        {
            outbound.Writer.TryComplete();
            inbound.Writer.TryComplete();
            base.Dispose(disposing);
        }
    }
}

public static class TestData
{
    public static readonly HostIdentity Host = new("3f2b8c1e-5d47-4a90-9c6e-1b7a2d8e4f05", "Test host", "0.1.0");

    public static Envelope Hello(string deviceId = "dp-a1b2c3d4e5f6", uint seq = 1, uint protocol = 1,
        Transport transport = Transport.Usb) => new()
        {
            Seq = seq,
            Hello = new Hello
            {
                ProtocolVersion = protocol,
                FirmwareVersion = "0.1.0",
                DeviceId = deviceId,
                BoardId = "esp32-2424s012",
                Width = 240,
                Height = 240,
                Transport = transport,
            },
        };

    public static Envelope KeyEvent(uint seq) => new()
    {
        Seq = seq,
        KeyEvent = new KeyEvent { PageId = "main", KeyId = "k3", Press = PressType.Down },
    };

    public static byte[] Hex(string hex) => Convert.FromHexString(hex);

    /// <summary>Waits (real time) until the condition holds.</summary>
    public static async Task Eventually(Func<bool> condition, int timeoutMs = 5000)
    {
        var deadline = DateTime.UtcNow.AddMilliseconds(timeoutMs);
        while (!condition())
        {
            if (DateTime.UtcNow > deadline) throw new TimeoutException("condition not reached");
            await Task.Delay(5);
        }
    }

    public static string FindRepoFile(string relative)
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            var candidate = Path.Combine(dir.FullName, relative);
            if (File.Exists(candidate)) return candidate;
        }
        throw new FileNotFoundException($"{relative} not found above {AppContext.BaseDirectory}");
    }
}
