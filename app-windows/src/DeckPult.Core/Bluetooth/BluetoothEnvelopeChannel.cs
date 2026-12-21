using System.Threading.Channels;
using DeckPult.Core.Link;
using DeckPult.Core.Usb;

namespace DeckPult.Core.Bluetooth;

/// <summary>
/// Envelopes over the deck's Bluetooth data service (LINK.md, "Bluetooth"): the frames of USB
/// (<c>0x00 COBS(envelope | CRC-32) 0x00</c>) as two byte streams cut into pieces of at most ATT MTU - 3 bytes.
/// Incoming pieces go through the USB decoder; bytes that are not a frame are ignored, so a lost piece costs one frame.
/// </summary>
/// <remarks>
/// Memory stays bounded both ways: the decoder has a fixed buffer, at most <see cref="MaxQueuedEnvelopes"/> decoded
/// envelopes wait for the reader (more ends the link: the host is not keeping up), and only one frame is being written
/// at a time, one piece after the other, each awaited until the system took it.
/// </remarks>
public sealed class BluetoothEnvelopeChannel : IEnvelopeChannel, IBluetoothReceiver
{
    public const int MaxQueuedEnvelopes = 64;

    private readonly ILinkLog _log;
    private readonly object _gate = new();
    private readonly UsbFrameDecoder _decoder = new();
    private readonly Channel<byte[]> _received = Channel.CreateBounded<byte[]>(
        new BoundedChannelOptions(MaxQueuedEnvelopes) { SingleReader = true, FullMode = BoundedChannelFullMode.Wait });
    private IBluetoothConnection? _connection;
    private volatile string? _lostReason;
    private int _writing;
    private int _disposed;

    public BluetoothEnvelopeChannel(string description, ILinkLog log)
    {
        Description = description;
        _log = log;
        _decoder.Envelope = OnEnvelope;
        // No log text travels over Bluetooth: whatever is not a frame is dropped (and only counted).
        _decoder.Log = (_, _) => IgnoredPieces++;
    }

    public LinkKind Kind => LinkKind.Bluetooth;
    public string Description { get; }
    public TimeSpan WriteTimeout => LinkLimits.BluetoothWriteTimeout;

    /// <summary>Why the link ended, for logs; null while it is up.</summary>
    public string? LostReason => _lostReason;

    /// <summary>Stretches between zero bytes that were not a valid frame (a piece was lost, noise). For diagnostics and tests.</summary>
    public int IgnoredPieces { get; private set; }

    /// <summary>Hands over the opened service. Call once, before the session starts.</summary>
    public void Attach(IBluetoothConnection connection)
    {
        if (Interlocked.CompareExchange(ref _connection, connection, null) is not null)
            throw new InvalidOperationException("already attached");
    }

    public void OnPiece(ReadOnlySpan<byte> piece)
    {
        lock (_gate)
        {
            if (_lostReason is not null) return;
            _decoder.Feed(piece);
        }
    }

    public void OnLost(string reason) => MarkLost(reason);

    private void OnEnvelope(byte[] envelope)
    {
        // Called under _gate by the decoder.
        if (_received.Writer.TryWrite(envelope)) return;
        _log.Write(LogLevel.Warning, $"Bluetooth {Description}: more than {MaxQueuedEnvelopes} envelopes waiting, dropping the link");
        MarkLost("receive queue full");
    }

    private void MarkLost(string reason)
    {
        if (Interlocked.CompareExchange(ref _lostReason, reason, null) is not null) return;
        _received.Writer.TryComplete();
    }

    public async ValueTask<byte[]?> ReceiveAsync(CancellationToken cancellationToken)
    {
        try
        {
            return await _received.Reader.ReadAsync(cancellationToken).ConfigureAwait(false);
        }
        catch (ChannelClosedException)
        {
            return null;
        }
    }

    public async ValueTask SendAsync(ReadOnlyMemory<byte> envelope, CancellationToken cancellationToken)
    {
        var connection = _connection ?? throw new InvalidOperationException("not attached");
        if (Interlocked.Exchange(ref _writing, 1) != 0) throw new InvalidOperationException("one writer at a time");
        try
        {
            var frame = UsbFrame.Encode(envelope.Span);
            var offset = 0;
            while (offset < frame.Length)
            {
                if (_lostReason is { } reason) throw new IOException($"Bluetooth link lost ({reason})");
                // Read the MTU for every piece: the system may renegotiate it while a frame is under way.
                var size = Math.Min(MaxPiece(connection.AttMtu), frame.Length - offset);
                await connection.WriteAsync(frame.AsMemory(offset, size), cancellationToken).ConfigureAwait(false);
                offset += size;
            }
        }
        finally
        {
            Volatile.Write(ref _writing, 0);
        }
    }

    /// <summary>Largest piece for an ATT MTU (LINK.md: up to ATT MTU - 3).</summary>
    public static int MaxPiece(int attMtu) => Math.Max(LinkLimits.MinAttMtu, attMtu) - LinkLimits.AttHeaderBytes;

    public async ValueTask DisposeAsync()
    {
        if (Interlocked.Exchange(ref _disposed, 1) != 0) return;
        MarkLost("closed");
        if (Interlocked.Exchange(ref _connection, null) is { } connection)
        {
            try
            {
                await connection.DisposeAsync().ConfigureAwait(false);
            }
            catch (Exception ex) when (ex is IOException or ObjectDisposedException or InvalidOperationException)
            {
                _log.Write(LogLevel.Debug, $"Bluetooth {Description}: release failed ({ex.GetType().Name})");
            }
        }
    }
}
