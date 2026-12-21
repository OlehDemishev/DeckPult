using DeckPult.Protocol;
using Google.Protobuf;

namespace DeckPult.Core.Link;

/// <summary>Who this host is, sent in every <c>HelloAck</c>.</summary>
public sealed record HostIdentity(string HostId, string HostName, string AppVersion);

public enum SessionState { Opening, Established, Closed }

public enum CloseReason
{
    None,
    /// <summary>USB and Bluetooth: no valid Hello within 5 s of opening (USB: leave the port alone; Bluetooth: unsubscribe
    /// and retry after 30 s or on reconnect).</summary>
    NoHello,
    /// <summary>Nothing valid received for 15 s.</summary>
    Silence,
    /// <summary>The transport ended (unplugged, socket closed, read error).</summary>
    ChannelClosed,
    /// <summary>The deck broke the protocol in a way that ends the link (wrong device id, undecodable Wi-Fi packet).</summary>
    Protocol,
    /// <summary>A newer link of the same kind to the same deck took over.</summary>
    Replaced,
    /// <summary>Closed by the app (key deleted, suspend, shutdown).</summary>
    Requested,
}

/// <summary>
/// The host side of the session of LINK.md, the same for every transport. Pure and single-threaded: the caller passes
/// the time in, and drains <see cref="DequeueOutgoing"/> and <see cref="DequeueDelivered"/> after every call.
/// <see cref="HostSession"/> drives it with a <see cref="TimeProvider"/>.
/// </summary>
/// <remarks>
/// Sequence numbers on USB and Bluetooth: the host opens with <c>Ping</c> seq 1 (repeated with seq 1 until <c>Hello</c>), so its next
/// message, <c>HelloAck</c>, is seq 2. A <c>HelloAck</c> with seq 1 would make the deck restart its session again
/// (LINK.md, "Opening"). On Wi-Fi the deck speaks first and <c>HelloAck</c> is seq 1.
/// </remarks>
public sealed class SessionCore
{
    public const uint CurrentProtocolVersion = (uint)ProtocolVersion.Current;

    private readonly LinkKind _kind;
    private readonly HostIdentity _host;
    private readonly string? _expectedDeviceId;
    private readonly Queue<Envelope> _outgoing = new();
    private readonly Queue<Envelope> _delivered = new();
    private DateTimeOffset _startedAt;
    private DateTimeOffset _lastValidAt;
    private DateTimeOffset _nextPingAt;
    private uint _nextSeq = 1;

    /// <param name="expectedDeviceId">Wi-Fi: the device id authenticated in the handshake; Hello must carry it.</param>
    public SessionCore(LinkKind kind, HostIdentity host, string? expectedDeviceId = null)
    {
        _kind = kind;
        _host = host;
        _expectedDeviceId = expectedDeviceId;
    }

    public LinkKind Kind => _kind;

    /// <summary>
    /// USB and Bluetooth: the host opens the session with <c>Ping</c> seq 1 every second until <c>Hello</c>, and gives
    /// up after 5 s (<see cref="CloseReason.NoHello"/>). On Wi-Fi the deck speaks first.
    /// </summary>
    public bool HostOpens => _kind is LinkKind.Usb or LinkKind.Bluetooth;
    public SessionState State { get; private set; } = SessionState.Opening;
    public CloseReason CloseReason { get; private set; }
    public Hello? Hello { get; private set; }
    public uint LastReceivedSeq { get; private set; }

    /// <summary>Highest <c>ack</c> the deck sent in this session: the last of our seqs it has handled (LINK.md rule 7).
    /// Starts again at 0 when the deck restarts its session.</summary>
    public uint LastReceivedAck { get; private set; }

    /// <summary>Seq of the last message queued by <see cref="TrySend(Envelope, out uint)"/>.</summary>
    private uint _lastQueuedSeq;

    /// <summary>Number of times the deck sent Hello again on an established link (it restarted its session).</summary>
    public int Restarts { get; private set; }

    /// <summary>The deck speaks another protocol version: only Hello, HelloAck, Ping, Pong and Error pass (rule 4).</summary>
    public bool VersionMismatch => Hello is not null && Hello.ProtocolVersion != CurrentProtocolVersion;

    public Envelope? DequeueOutgoing() => _outgoing.TryDequeue(out var e) ? e : null;
    public Envelope? DequeueDelivered() => _delivered.TryDequeue(out var e) ? e : null;

    public void Start(DateTimeOffset now)
    {
        _startedAt = now;
        _lastValidAt = now;
        if (HostOpens)
        {
            _nextSeq = 2;
            _outgoing.Enqueue(OpeningPing(now));
            _nextPingAt = now + LinkLimits.OpeningPingInterval;
        }
        else
        {
            _nextPingAt = DateTimeOffset.MaxValue;
        }
    }

    /// <summary>When <see cref="Tick"/> must run next at the latest.</summary>
    public DateTimeOffset NextDeadline(DateTimeOffset now)
    {
        if (State == SessionState.Closed) return DateTimeOffset.MaxValue;
        if (State == SessionState.Opening && HostOpens)
            return Min(_nextPingAt, _startedAt + LinkLimits.HelloTimeout);
        return Min(_nextPingAt, _lastValidAt + LinkLimits.SilenceTimeout);
    }

    public void Tick(DateTimeOffset now)
    {
        switch (State)
        {
            case SessionState.Opening when HostOpens:
                if (now - _startedAt >= LinkLimits.HelloTimeout)
                {
                    Close(CloseReason.NoHello);
                    return;
                }
                if (now >= _nextPingAt)
                {
                    _outgoing.Enqueue(OpeningPing(now));
                    _nextPingAt = now + LinkLimits.OpeningPingInterval;
                }
                break;
            case SessionState.Opening:
            case SessionState.Established:
                if (now - _lastValidAt >= LinkLimits.SilenceTimeout)
                {
                    Close(CloseReason.Silence);
                    return;
                }
                if (State == SessionState.Established && now >= _nextPingAt)
                {
                    Queue(new Envelope { Ping = new Ping { TimestampMs = UnixMs(now) } });
                    _nextPingAt = now + LinkLimits.PingInterval;
                }
                break;
        }
    }

    /// <summary>Raw envelope bytes from the transport. An undecodable envelope is ignored (it is not "valid").</summary>
    public void Receive(ReadOnlySpan<byte> bytes, DateTimeOffset now)
    {
        if (State == SessionState.Closed) return;
        Envelope envelope;
        try
        {
            envelope = Envelope.Parser.ParseFrom(bytes);
        }
        catch (InvalidProtocolBufferException)
        {
            // Wi-Fi: a packet that decrypts but does not decode is malformed and ends the link (LINK.md).
            if (_kind == LinkKind.Wifi) Close(CloseReason.Protocol);
            return;
        }
        Receive(envelope, now);
    }

    public void Receive(Envelope envelope, DateTimeOffset now)
    {
        if (State == SessionState.Closed) return;
        // Rule 3: every decodable Envelope counts as activity, even one that is not allowed at this point.
        _lastValidAt = now;
        LastReceivedSeq = envelope.Seq;
        var accepted = State == SessionState.Opening ? ReceiveOpening(envelope, now) : ReceiveEstablished(envelope, now);
        if (!accepted || State != SessionState.Established) return;
        if (envelope.BodyCase == Envelope.BodyOneofCase.Hello) LastReceivedAck = 0; // a new session counts from 0
        else if (envelope.Ack > LastReceivedAck) LastReceivedAck = envelope.Ack;
    }

    private bool ReceiveOpening(Envelope envelope, DateTimeOffset now)
    {
        switch (envelope.BodyCase)
        {
            case Envelope.BodyOneofCase.Hello:
                if (!AcceptHello(envelope)) return false;
                State = SessionState.Established;
                Queue(MakeHelloAck());
                _nextPingAt = now + LinkLimits.PingInterval;
                return true;
            case Envelope.BodyOneofCase.Ping:
                // USB and Bluetooth: the opening Ping (seq 1) restarts the deck's session anyway; any other host message
                // now would carry seq 2 before HelloAck, so a Ping from a stale deck session stays unanswered.
                if (!HostOpens) Queue(new Envelope { Pong = new Pong { TimestampMs = envelope.Ping.TimestampMs } });
                return true;
            case Envelope.BodyOneofCase.Pong:
            case Envelope.BodyOneofCase.Error:
                return true;
            default:
                return false; // rule 2: nothing else before HelloAck
        }
    }

    private bool ReceiveEstablished(Envelope envelope, DateTimeOffset now)
    {
        switch (envelope.BodyCase)
        {
            case Envelope.BodyOneofCase.Hello:
                if (!AcceptHello(envelope)) return false;
                Restarts++;
                Queue(MakeHelloAck());
                _delivered.Enqueue(envelope);
                return true;
            case Envelope.BodyOneofCase.Ping:
                Queue(new Envelope { Pong = new Pong { TimestampMs = envelope.Ping.TimestampMs } });
                return true;
            case Envelope.BodyOneofCase.Pong:
                return true;
            case Envelope.BodyOneofCase.Error:
                _delivered.Enqueue(envelope);
                return true;
            case Envelope.BodyOneofCase.None:
            case Envelope.BodyOneofCase.HelloAck:
                return false;
            default:
                if (VersionMismatch) return false;
                _delivered.Enqueue(envelope);
                return true;
        }
    }

    /// <summary>LINK.md, "Session": <c>dp-</c> followed by the chip's MAC as 12 lowercase hex digits.</summary>
    public static bool IsWellFormedDeviceId(string id) =>
        id.Length == 15 && id.StartsWith("dp-", StringComparison.Ordinal) && id.Skip(3).All(c => c is >= '0' and <= '9' or >= 'a' and <= 'f');

    private bool AcceptHello(Envelope envelope)
    {
        var hello = envelope.Hello;
        var id = hello.DeviceId;
        if (!IsWellFormedDeviceId(id))
        {
            // Rule 6: Error, no HelloAck.
            Queue(new Envelope
            {
                Error = new Error { Code = ErrorCode.UnexpectedMessage, Message = "malformed device_id", InReplyTo = envelope.Seq },
            });
            return false;
        }
        if (_expectedDeviceId is not null && id != _expectedDeviceId)
        {
            Close(CloseReason.Protocol);
            return false;
        }
        if (Hello is not null && Hello.DeviceId != id)
        {
            // Another deck behind the same link: treat it as a new link, not as the same deck.
            Close(CloseReason.Protocol);
            return false;
        }
        Hello = hello;
        return true;
    }

    /// <summary>Whether <paramref name="body"/> may be sent now (rule 2 and rule 4).</summary>
    public bool CanSend(Envelope.BodyOneofCase body) =>
        State == SessionState.Established
        && (!VersionMismatch || body is Envelope.BodyOneofCase.Ping or Envelope.BodyOneofCase.Pong or Envelope.BodyOneofCase.Error);

    /// <summary>Queues a message from the app (seq and ack are set here). False if it may not be sent now.</summary>
    public bool TrySend(Envelope body) => TrySend(body, out _);

    /// <summary>As <see cref="TrySend(Envelope)"/>, and tells the seq the message got.</summary>
    public bool TrySend(Envelope body, out uint seq)
    {
        seq = 0;
        if (!CanSend(body.BodyCase)) return false;
        Queue(body.Clone());
        seq = _lastQueuedSeq;
        return true;
    }

    public void Close(CloseReason reason)
    {
        if (State == SessionState.Closed) return;
        State = SessionState.Closed;
        CloseReason = reason;
        _outgoing.Clear();
    }

    private void Queue(Envelope envelope)
    {
        envelope.Seq = _nextSeq++;
        _lastQueuedSeq = envelope.Seq;
        if (_nextSeq == 0) _nextSeq = 2; // wrap without ever producing seq 0 or a session-restarting seq 1
        envelope.Ack = LastReceivedSeq;
        _outgoing.Enqueue(envelope);
    }

    private Envelope OpeningPing(DateTimeOffset now) =>
        new() { Seq = 1, Ack = LastReceivedSeq, Ping = new Ping { TimestampMs = UnixMs(now) } };

    private Envelope MakeHelloAck() => new()
    {
        HelloAck = new HelloAck
        {
            ProtocolVersion = CurrentProtocolVersion,
            // The deck has fixed-size fields for these; a longer string would make the whole HelloAck undecodable.
            HostName = Utf8Text.Truncate(_host.HostName, Utf8Text.MaxHostNameBytes),
            AppVersion = Utf8Text.Truncate(_host.AppVersion, Utf8Text.MaxAppVersionBytes),
            FirmwareUpdateAvailable = Hello!.ProtocolVersion < CurrentProtocolVersion,
            HostId = _host.HostId,
        },
    };

    private static ulong UnixMs(DateTimeOffset now) => (ulong)Math.Max(0, now.ToUnixTimeMilliseconds());
    private static DateTimeOffset Min(DateTimeOffset a, DateTimeOffset b) => a < b ? a : b;
}
