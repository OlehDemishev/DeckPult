using DeckPult.Core.Link;

namespace DeckPult.Core.Usb;

/// <summary>A present serial port of a USB device.</summary>
/// <param name="InstanceId">Stable id of the USB device instance; a re-plug may give the same id.</param>
public sealed record SerialPortInfo(string PortName, int VendorId, int ProductId, string InstanceId);

/// <summary>The port is held by another program (Windows: ERROR_ACCESS_DENIED on open).</summary>
public sealed class SerialPortBusyException(string message) : IOException(message);

/// <summary>Platform side of USB: listing ports, plug notifications, opening. Windows: <c>DeckPult.Windows</c>.</summary>
public interface ISerialPortProvider
{
    /// <summary>Present USB serial ports, any vendor. Must not throw for a single odd device.</summary>
    IReadOnlyList<SerialPortInfo> GetPorts();

    /// <summary>A serial device appeared or disappeared. May fire on any thread, possibly several times per change.</summary>
    event Action? PortsChanged;

    /// <summary>
    /// Opens the port with DTR and RTS asserted (and never toggles them later). Throws
    /// <see cref="SerialPortBusyException"/> when another program holds it, <see cref="IOException"/> otherwise.
    /// The stream's reads return 0 only when the port is gone.
    /// </summary>
    Task<Stream> OpenAsync(string portName, CancellationToken cancellationToken);
}

/// <summary>
/// Finds decks on USB and keeps one session per port (LINK.md, "USB"): only vendor 0x303A; a busy port, and a port whose
/// deck answered once and then fell silent, is retried every 5 s; a port that never gave a valid Hello is closed and
/// left alone until it is unplugged. Nothing here runs on the UI thread.
/// </summary>
public sealed class UsbLinkManager : IAsyncDisposable
{
    /// <summary>The serial chip in front of some boards (CH340 and its family).</summary>
    private const int WchVendorId = 0x1A86;

    private readonly ISerialPortProvider _provider;
    private readonly DeckRegistry _registry;
    private readonly HostIdentity _host;
    private readonly TimeProvider _time;
    private readonly ILinkLog _log;
    private readonly SemaphoreSlim _scanLock = new(1, 1);
    private readonly Dictionary<string, PortEntry> _ports = new(StringComparer.Ordinal);
    private readonly object _gate = new();
    private ITimer? _timer;
    private bool _suspended;
    private bool _disposed;
    private bool _held;
    private int _rescanQueued;

    public UsbLinkManager(ISerialPortProvider provider, DeckRegistry registry, HostIdentity host, TimeProvider time, ILinkLog log)
    {
        _provider = provider;
        _registry = registry;
        _host = host;
        _time = time;
        _log = log;
    }

    /// <summary>The deck's own log text, prefixed with the port name.</summary>
    public event Action<string, string>? DeviceLog;

    public void Start()
    {
        _provider.PortsChanged += QueueRescan;
        _timer = _time.CreateTimer(_ => QueueRescan(), null, LinkLimits.UsbBusyRetry, LinkLimits.UsbBusyRetry);
        QueueRescan();
    }

    /// <summary>System is going to sleep: close every port (handles do not survive it reliably).</summary>
    public async Task SuspendAsync()
    {
        List<HostSession> sessions;
        lock (_gate)
        {
            _suspended = true;
            sessions = _ports.Values.Select(p => p.Session).OfType<HostSession>().ToList();
            _ports.Clear(); // forget "left alone" too: after sleep the deck counts as plugged in again
        }
        foreach (var session in sessions) session.Close(CloseReason.Requested);
        await Task.WhenAll(sessions.Select(s => s.Completion)).ConfigureAwait(false);
    }

    public void Resume()
    {
        lock (_gate) _suspended = false;
        QueueRescan();
    }

    /// <summary>USB serial ports of the chips DeckPult runs on that hold no deck: where a new board can be.</summary>
    public IReadOnlyList<string> BoardPorts()
    {
        var ports = _provider.GetPorts().Where(p => p.VendorId is LinkLimits.EspressifVendorId or WchVendorId).ToList();
        lock (_gate)
            return ports.Where(p => !_ports.TryGetValue(Key(p), out var e) || e.Session?.Hello is null && !e.DeckAnswered)
                .Select(p => p.PortName).Order(StringComparer.Ordinal).ToList();
    }

    /// <summary>
    /// Lets go of every port without a deck and opens none until <see cref="Release"/>: a flashing tool needs them, also
    /// when the board restarts and its port comes back.
    /// </summary>
    public async Task HoldAsync()
    {
        await _scanLock.WaitAsync().ConfigureAwait(false);
        var sessions = new List<HostSession>();
        try
        {
            lock (_gate)
            {
                _held = true;
                foreach (var (key, entry) in _ports.ToList())
                {
                    if (entry.Session?.Hello is not null) continue;
                    if (entry.Session is { } session) sessions.Add(session);
                    _ports.Remove(key);
                }
            }
        }
        finally
        {
            _scanLock.Release();
        }
        foreach (var session in sessions) session.Close(CloseReason.Requested);
        await Task.WhenAll(sessions.Select(s => s.Completion)).ConfigureAwait(false);
    }

    public void Release()
    {
        lock (_gate) _held = false;
        QueueRescan();
    }

    /// <summary>For tests: runs one scan now.</summary>
    public Task RescanAsync() => ScanAsync();

    private void QueueRescan()
    {
        if (Interlocked.Exchange(ref _rescanQueued, 1) == 1) return;
        _ = Task.Run(async () =>
        {
            Interlocked.Exchange(ref _rescanQueued, 0);
            await ScanAsync().ConfigureAwait(false);
        });
    }

    private async Task ScanAsync()
    {
        await _scanLock.WaitAsync().ConfigureAwait(false);
        try
        {
            lock (_gate)
                if (_suspended || _disposed || _held) return;
            IReadOnlyList<SerialPortInfo> present;
            try
            {
                present = _provider.GetPorts().Where(p => p.VendorId == LinkLimits.EspressifVendorId).ToList();
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidOperationException
                                           or System.ComponentModel.Win32Exception)
            {
                _log.Write(LogLevel.Warning, $"usb: listing ports failed ({ex.GetType().Name})");
                return;
            }

            var now = _time.GetUtcNow();
            var toOpen = new List<SerialPortInfo>();
            var toClose = new List<HostSession>();
            lock (_gate)
            {
                var keys = present.Select(Key).ToHashSet(StringComparer.Ordinal);
                foreach (var gone in _ports.Keys.Where(k => !keys.Contains(k)).ToList())
                {
                    if (_ports[gone].Session is { } session) toClose.Add(session);
                    _ports.Remove(gone); // unplugged: a port left alone may be tried again next time
                }
                foreach (var port in present)
                {
                    var key = Key(port);
                    if (!_ports.TryGetValue(key, out var entry))
                    {
                        _ports[key] = new PortEntry { State = PortState.Opening };
                        toOpen.Add(port);
                    }
                    else if (entry.State == PortState.Retry && now >= entry.RetryAt)
                    {
                        entry.State = PortState.Opening;
                        toOpen.Add(port);
                    }
                }
            }
            foreach (var session in toClose) session.Close(CloseReason.ChannelClosed);
            foreach (var port in toOpen) await OpenAsync(port).ConfigureAwait(false);
        }
        finally
        {
            _scanLock.Release();
        }
    }

    private async Task OpenAsync(SerialPortInfo port)
    {
        var key = Key(port);
        Stream stream;
        try
        {
            using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(10));
            stream = await _provider.OpenAsync(port.PortName, timeout.Token).ConfigureAwait(false);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or OperationCanceledException
                                       or System.ComponentModel.Win32Exception)
        {
            var busy = ex is SerialPortBusyException;
            _log.Write(busy ? LogLevel.Debug : LogLevel.Info, $"usb {port.PortName}: " + (busy ? "busy, retrying" : $"open failed ({ex.GetType().Name})"));
            SetRetry(key);
            return;
        }

        var channel = new SerialEnvelopeChannel(stream, port.PortName, _log);
        channel.DeviceLog += line => DeviceLog?.Invoke(port.PortName, line);
        var session = new HostSession(channel, _host, _time, _log);
        _registry.Track(session);
        lock (_gate)
        {
            if (!_ports.TryGetValue(key, out var entry) || _suspended || _disposed)
            {
                // Unplugged or suspended while opening.
                _ = session.DisposeAsync().AsTask();
                return;
            }
            entry.State = PortState.Active;
            entry.Session = session;
        }
        _log.Write(LogLevel.Debug, $"usb {port.PortName}: opened");
        session.Start();
        _ = session.Completion.ContinueWith(t => OnSessionEnded(key, session, t.Result), TaskScheduler.Default);
    }

    private void OnSessionEnded(string key, HostSession session, CloseReason reason)
    {
        lock (_gate)
        {
            if (!_ports.TryGetValue(key, out var entry) || entry.Session != session) return;
            entry.Session = null;
            if (session.Hello is not null) entry.DeckAnswered = true;
            if (reason == CloseReason.NoHello && !entry.DeckAnswered)
            {
                // Never a DeckPult here (another ESP32 project, a flashing tool): hands off until it is plugged in again.
                entry.State = PortState.LeftAlone;
                _log.Write(LogLevel.Info, $"usb {session.Description}: no DeckPult answered, leaving the port alone");
                return;
            }
            // A deck answered on this port before and fell silent, or the port failed without an unplug notification:
            // try again every 5 s (LINK.md, "Which ports the app opens").
            entry.State = PortState.Retry;
            entry.RetryAt = _time.GetUtcNow() + LinkLimits.UsbBusyRetry;
        }
    }

    private void SetRetry(string key)
    {
        lock (_gate)
        {
            if (!_ports.TryGetValue(key, out var entry)) return;
            entry.State = PortState.Retry;
            entry.RetryAt = _time.GetUtcNow() + LinkLimits.UsbBusyRetry;
        }
    }

    private static string Key(SerialPortInfo port) => port.InstanceId + "|" + port.PortName;

    public async ValueTask DisposeAsync()
    {
        _provider.PortsChanged -= QueueRescan;
        _timer?.Dispose();
        List<HostSession> sessions;
        lock (_gate)
        {
            _disposed = true;
            sessions = _ports.Values.Select(p => p.Session).OfType<HostSession>().ToList();
            _ports.Clear();
        }
        foreach (var session in sessions) await session.DisposeAsync().ConfigureAwait(false);
    }

    private enum PortState { Opening, Active, Retry, LeftAlone }

    private sealed class PortEntry
    {
        public PortState State;
        public DateTimeOffset RetryAt;
        public HostSession? Session;
        /// <summary>A deck sent Hello on this port since it was plugged in.</summary>
        public bool DeckAnswered;
    }

    /// <summary>For tests and diagnostics: ports currently left alone.</summary>
    public IReadOnlyList<string> PortsLeftAlone
    {
        get
        {
            lock (_gate) return _ports.Where(p => p.Value.State == PortState.LeftAlone).Select(p => p.Key.Split('|')[^1]).ToList();
        }
    }
}
