using System.Threading.Channels;
using DeckPult.Protocol;
using Google.Protobuf;

namespace DeckPult.Core.Link;

public enum SendResult
{
    Sent,
    /// <summary>Not written: the session is not established, or the message is not allowed (version mismatch).</summary>
    NotReady,
    /// <summary>Not written: the link is closed.</summary>
    Closed,
    /// <summary>The write failed part-way; the deck may or may not have it. Never resend (LINK.md: never twice).</summary>
    Failed,
}

/// <summary>
/// Names one session on one link. A deck that restarts its session on the same link (sends Hello again, its seqs start
/// over) gets a new token, so an <c>ack</c> of the old session is never taken for one of the new.
/// </summary>
public readonly record struct LinkToken(long Session, int Epoch)
{
    public override string ToString() => $"{Session}.{Epoch}";
}

/// <summary>Outcome of a send that the caller wants to follow (LINK.md rule 7): the link and the seq it used.</summary>
public readonly record struct SentMessage(SendResult Result, LinkKind Link, LinkToken Token, uint Seq)
{
    public static SentMessage NotSent(SendResult result) => new(result, default, default, 0);
}

/// <summary>
/// Runs a <see cref="SessionCore"/> over one <see cref="IEnvelopeChannel"/>. Every state change happens on one internal
/// loop, so the core needs no locks and writes to the channel never overlap. Timing uses the given
/// <see cref="TimeProvider"/> (a fake one in tests).
/// Events are raised on the loop: keep handlers short and never block in them.
/// </summary>
public sealed class HostSession : IAsyncDisposable
{
    private readonly IEnvelopeChannel _channel;
    private readonly TimeProvider _time;
    private readonly ILinkLog _log;
    private readonly SessionCore _core;
    private readonly Channel<Work> _work = Channel.CreateUnbounded<Work>(new UnboundedChannelOptions { SingleReader = true });
    private readonly CancellationTokenSource _stop = new();
    private readonly TaskCompletionSource<CloseReason> _completion = new(TaskCreationOptions.RunContinuationsAsynchronously);
    private ITimer? _timer;
    private static long s_nextId;
    private readonly long _id = Interlocked.Increment(ref s_nextId);
    private volatile int _epoch;
    private uint _reportedAck;
    private int _started;
    private volatile bool _established;
    private volatile Hello? _hello;

    public HostSession(IEnvelopeChannel channel, HostIdentity host, TimeProvider time, ILinkLog log,
        string? expectedDeviceId = null)
    {
        _channel = channel;
        _time = time;
        _log = log;
        _core = new SessionCore(channel.Kind, host, expectedDeviceId);
    }

    public LinkKind Kind => _channel.Kind;

    /// <summary>This session on this link; changes when the deck restarts its session.</summary>
    /// <summary>Counts up: a newer session has a higher one.</summary>
    internal long Id => _id;

    public LinkToken Token => new(_id, _epoch);
    public string Description => _channel.Description;
    public bool IsEstablished => _established && !_completion.Task.IsCompleted;

    /// <summary>The deck's latest Hello; null until established.</summary>
    public Hello? Hello => _hello;
    public string? DeviceId => _hello?.DeviceId;
    public bool VersionMismatch => _hello is { } h && h.ProtocolVersion != SessionCore.CurrentProtocolVersion;

    /// <summary>Completes with the reason once the link is closed and the channel disposed.</summary>
    public Task<CloseReason> Completion => _completion.Task;

    /// <summary>Hello accepted and HelloAck queued. Raised again (with the new Hello) when the deck restarts its session.</summary>
    public event Action<HostSession>? Established;

    /// <summary>A message from the deck for the app (everything except the session's own Hello/Ping/Pong traffic).</summary>
    public event Action<HostSession, Envelope>? MessageReceived;

    public event Action<HostSession, CloseReason>? Closed;

    /// <summary>The deck acknowledged our messages up to this seq (raised after the messages of the same envelope).</summary>
    public event Action<HostSession, LinkToken, uint>? AckReceived;

    /// <summary>Starts the loop; <see cref="Completion"/> tells when it ended.</summary>
    public void Start()
    {
        if (Interlocked.Exchange(ref _started, 1) != 0) return;
        _timer = _time.CreateTimer(_ => _work.Writer.TryWrite(Work.Tick), null, Timeout.InfiniteTimeSpan, Timeout.InfiniteTimeSpan);
        _ = Task.Run(ReadLoopAsync);
        _ = Task.Run(RunLoopAsync);
    }

    /// <summary>Sends a message on this link. Seq and ack are filled in.</summary>
    public async ValueTask<SendResult> SendAsync(Envelope body, CancellationToken cancellationToken = default) =>
        (await SendTrackedAsync(body, cancellationToken).ConfigureAwait(false)).Result;

    /// <summary>As <see cref="SendAsync"/>, and tells the token and seq the message went out with.</summary>
    public async ValueTask<SentMessage> SendTrackedAsync(Envelope body, CancellationToken cancellationToken = default)
    {
        if (_completion.Task.IsCompleted) return SentMessage.NotSent(SendResult.Closed);
        if (Volatile.Read(ref _started) == 0) return SentMessage.NotSent(SendResult.NotReady);
        var request = new Work(WorkKind.Send, body, new TaskCompletionSource<SentMessage>(TaskCreationOptions.RunContinuationsAsynchronously));
        if (!_work.Writer.TryWrite(request)) return SentMessage.NotSent(SendResult.Closed);
        using (cancellationToken.Register(() => request.Reply!.TrySetCanceled(cancellationToken)))
            return await request.Reply!.Task.ConfigureAwait(false);
    }

    public void Close(CloseReason reason = CloseReason.Requested)
    {
        if (!_work.Writer.TryWrite(new Work(WorkKind.Close, reason))) return;
    }

    public async ValueTask DisposeAsync()
    {
        Close();
        if (Volatile.Read(ref _started) == 0)
        {
            _completion.TrySetResult(CloseReason.Requested);
            await _channel.DisposeAsync().ConfigureAwait(false);
        }
        else
        {
            await Completion.ConfigureAwait(false);
        }
    }

    private async Task ReadLoopAsync()
    {
        try
        {
            while (!_stop.IsCancellationRequested)
            {
                var envelope = await _channel.ReceiveAsync(_stop.Token).ConfigureAwait(false);
                if (envelope is null) break;
                _work.Writer.TryWrite(new Work(WorkKind.Received, envelope));
            }
        }
        catch (OperationCanceledException)
        {
        }
        catch (Exception ex) when (ex is IOException or ObjectDisposedException or InvalidOperationException
                                       or UnauthorizedAccessException or System.Net.WebSockets.WebSocketException)
        {
            _log.Write(LogLevel.Debug, $"{Kind} {Description}: read ended ({ex.GetType().Name})");
        }
        _work.Writer.TryWrite(new Work(WorkKind.ChannelEnded));
    }

    private async Task RunLoopAsync()
    {
        var started = _time.GetUtcNow();
        _core.Start(started);
        if (await FlushAsync().ConfigureAwait(false)) Reschedule(started);
        else _work.Writer.TryWrite(new Work(WorkKind.Close, CloseReason.ChannelClosed));
        await foreach (var work in _work.Reader.ReadAllAsync().ConfigureAwait(false))
        {
            var now = _time.GetUtcNow();
            switch (work.Kind)
            {
                case WorkKind.Received:
                    var wasEstablished = _core.State == SessionState.Established;
                    var restarts = _core.Restarts;
                    _core.Receive((byte[])work.Payload!, now);
                    if (_core.Hello is { } hello && (!wasEstablished || restarts != _core.Restarts)
                        && _core.State == SessionState.Established)
                    {
                        _hello = hello;
                        _epoch = _core.Restarts;
                        _reportedAck = 0;
                        _established = true;
                        _log.Write(LogLevel.Info, $"{Kind} {Description}: session with {hello.DeviceId}"
                            + (_core.VersionMismatch ? $" (protocol {hello.ProtocolVersion}, app speaks {SessionCore.CurrentProtocolVersion})" : ""));
                        // HelloAck goes out before anyone else may send.
                        await FlushAsync().ConfigureAwait(false);
                        Raise(() => Established?.Invoke(this));
                    }
                    break;
                case WorkKind.Tick:
                    _core.Tick(now);
                    break;
                case WorkKind.Send:
                    var envelope = (Envelope)work.Payload!;
                    if (work.Reply!.Task.IsCompleted) break; // cancelled by the caller
                    if (_core.State == SessionState.Closed) work.Reply.TrySetResult(SentMessage.NotSent(SendResult.Closed));
                    else if (!_core.TrySend(envelope, out var seq)) work.Reply.TrySetResult(SentMessage.NotSent(SendResult.NotReady));
                    else
                    {
                        var token = Token;
                        var sent = await FlushAsync().ConfigureAwait(false) ? SendResult.Sent : SendResult.Failed;
                        work.Reply.TrySetResult(new SentMessage(sent, Kind, token, seq));
                    }
                    break;
                case WorkKind.ChannelEnded:
                    _core.Close(CloseReason.ChannelClosed);
                    break;
                case WorkKind.Close:
                    _core.Close((CloseReason)work.Payload!);
                    break;
            }

            while (_core.DequeueDelivered() is { } message) Raise(() => MessageReceived?.Invoke(this, message));
            if (_established && _core.State == SessionState.Established && _core.LastReceivedAck > _reportedAck)
            {
                _reportedAck = _core.LastReceivedAck;
                var (token, ack) = (Token, _reportedAck);
                Raise(() => AckReceived?.Invoke(this, token, ack));
            }
            if (_core.State != SessionState.Closed) await FlushAsync().ConfigureAwait(false);
            if (_core.State == SessionState.Closed) break;
            Reschedule(now);
        }
        await ShutdownAsync().ConfigureAwait(false);
    }

    /// <summary>Writes every queued envelope. False if a write failed (the session is then closed).</summary>
    private async ValueTask<bool> FlushAsync()
    {
        while (_core.DequeueOutgoing() is { } envelope)
        {
            try
            {
                using var timeout = CancellationTokenSource.CreateLinkedTokenSource(_stop.Token);
                timeout.CancelAfter(_channel.WriteTimeout);
                await _channel.SendAsync(envelope.ToByteArray(), timeout.Token).ConfigureAwait(false);
            }
            catch (Exception ex) when (ex is IOException or ObjectDisposedException or OperationCanceledException
                                           or InvalidOperationException or UnauthorizedAccessException
                                           or System.Net.WebSockets.WebSocketException)
            {
                _log.Write(LogLevel.Debug, $"{Kind} {Description}: write failed ({ex.GetType().Name})");
                _core.Close(CloseReason.ChannelClosed);
                return false;
            }
        }
        return true;
    }

    private void Reschedule(DateTimeOffset now)
    {
        var deadline = _core.NextDeadline(now);
        if (deadline == DateTimeOffset.MaxValue) return;
        var due = deadline - now;
        _timer?.Change(due < TimeSpan.Zero ? TimeSpan.Zero : due, Timeout.InfiniteTimeSpan);
    }

    private async Task ShutdownAsync()
    {
        _work.Writer.TryComplete();
        _stop.Cancel();
        _timer?.Dispose();
        try
        {
            await _channel.DisposeAsync().ConfigureAwait(false);
        }
        catch (Exception ex) when (ex is IOException or ObjectDisposedException or UnauthorizedAccessException
                                       or System.Net.WebSockets.WebSocketException)
        {
        }
        // Fail sends that were queued after the close.
        while (_work.Reader.TryRead(out var left)) left.Reply?.TrySetResult(SentMessage.NotSent(SendResult.Closed));
        var reason = _core.CloseReason;
        _log.Write(reason is CloseReason.NoHello or CloseReason.Silence or CloseReason.Protocol ? LogLevel.Info : LogLevel.Debug,
            $"{Kind} {Description}: closed ({reason})");
        Raise(() => Closed?.Invoke(this, reason));
        _completion.TrySetResult(reason);
    }

    private void Raise(Action handler)
    {
        try
        {
            handler();
        }
        catch (Exception ex)
        {
            // A faulty subscriber must not take the link down.
            _log.Write(LogLevel.Error, $"{Kind} {Description}: event handler threw {ex.GetType().Name}");
        }
    }

    private enum WorkKind { Received, Tick, Send, ChannelEnded, Close }

    private sealed record Work(WorkKind Kind, object? Payload = null, TaskCompletionSource<SentMessage>? Reply = null)
    {
        public static readonly Work Tick = new(WorkKind.Tick);
    }
}
