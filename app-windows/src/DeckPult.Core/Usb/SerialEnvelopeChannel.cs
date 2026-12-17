using System.Text;
using DeckPult.Core.Link;

namespace DeckPult.Core.Usb;

/// <summary>
/// Envelopes over a serial byte stream (LINK.md, "USB"): frames between zero bytes, everything else is the deck's
/// log text. Works on any <see cref="Stream"/>; tests use an in-memory duplex stream, the app a Windows COM port.
/// </summary>
public sealed class SerialEnvelopeChannel : IEnvelopeChannel
{
    private readonly Stream _stream;
    private readonly ILinkLog _log;
    private readonly UsbFrameDecoder _decoder = new();
    private readonly Queue<byte[]> _received = new();
    private readonly byte[] _readBuffer = new byte[4096];
    private readonly StringBuilder _logLine = new();
    private int _disposed;

    public SerialEnvelopeChannel(Stream stream, string description, ILinkLog log)
    {
        _stream = stream;
        _log = log;
        Description = description;
        _decoder.Envelope = _received.Enqueue;
        _decoder.Log = OnLogPiece;
    }

    public LinkKind Kind => LinkKind.Usb;
    public string Description { get; }

    /// <summary>Lines of the deck's own log text, for diagnostics. Raised on the reading thread.</summary>
    public event Action<string>? DeviceLog;

    public async ValueTask<byte[]?> ReceiveAsync(CancellationToken cancellationToken)
    {
        while (true)
        {
            if (_received.TryDequeue(out var envelope)) return envelope;
            var count = await _stream.ReadAsync(_readBuffer, cancellationToken).ConfigureAwait(false);
            if (count == 0) return null;
            _decoder.Feed(_readBuffer.AsSpan(0, count));
        }
    }

    public async ValueTask SendAsync(ReadOnlyMemory<byte> envelope, CancellationToken cancellationToken)
    {
        var frame = UsbFrame.Encode(envelope.Span);
        await _stream.WriteAsync(frame, cancellationToken).ConfigureAwait(false);
        await _stream.FlushAsync(cancellationToken).ConfigureAwait(false);
    }

    private void OnLogPiece(ReadOnlyMemory<byte> piece, bool truncated)
    {
        if (DeviceLog is null) return;
        var text = Encoding.UTF8.GetString(piece.Span);
        foreach (var ch in text)
        {
            if (ch == '\n' || _logLine.Length >= UsbFrameDecoder.MaxLogPiece)
            {
                EmitLine();
                if (ch == '\n') continue;
            }
            if (ch != '\r' && (!char.IsControl(ch) || ch == '\t')) _logLine.Append(ch);
        }
        // The deck ends every log line with 0x00 (LINK.md), so a piece is a complete line even without '\n'.
        EmitLine();
    }

    private void EmitLine()
    {
        if (_logLine.Length == 0) return;
        var line = _logLine.ToString();
        _logLine.Clear();
        try
        {
            DeviceLog?.Invoke(line);
        }
        catch (Exception ex)
        {
            _log.Write(LogLevel.Error, $"device log handler threw {ex.GetType().Name}");
        }
    }

    public async ValueTask DisposeAsync()
    {
        if (Interlocked.Exchange(ref _disposed, 1) != 0) return;
        try
        {
            await _stream.DisposeAsync().ConfigureAwait(false);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ObjectDisposedException)
        {
            // An unplugged port may fail to close; the handle is released anyway.
        }
    }
}
