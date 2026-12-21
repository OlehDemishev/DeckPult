using DeckPult.Core.Link;

namespace DeckPult.Core.Bluetooth;

/// <summary>What the app is doing with one paired deck (for diagnostics and tests).</summary>
public enum BluetoothDeckState
{
    /// <summary>The system has no connection to it; nothing to do until it connects.</summary>
    Disconnected,
    Opening,
    /// <summary>Subscribed; the session is opening or established.</summary>
    Active,
    /// <summary>The last attempt failed or gave no Hello: next try at <c>RetryAt</c> or when the deck reconnects.</summary>
    Waiting,
}

/// <summary>
/// Keeps one session per connected deck on Bluetooth (LINK.md, "Bluetooth"): subscribes to TX, opens the session like
/// USB, and when no <c>Hello</c> comes within 5 s unsubscribes and tries again after 30 s or as soon as the deck
/// reconnects. Every failure of the platform is logged and contained: Bluetooth that is missing, off or broken never
/// affects USB or Wi-Fi. Nothing here runs on the UI thread.
/// </summary>
public sealed class BluetoothLinkManager : IAsyncDisposable
{
    private static readonly TimeSpan OpenTimeout = TimeSpan.FromSeconds(30);

    private readonly IBluetoothProvider _provider;
    private readonly DeckRegistry _registry;
    private readonly HostIdentity _host;
    private readonly TimeProvider _time;
    private readonly ILinkLog _log;
    private readonly SemaphoreSlim _scanLock = new(1, 1);
    private readonly Dictionary<string, Entry> _decks = new(StringComparer.Ordinal);
    private readonly object _gate = new();
    private ITimer? _timer;
    private bool _suspended;
    private bool _disposed;
    private bool _listingFailedLogged;
    private int _rescanQueued;

    public BluetoothLinkManager(IBluetoothProvider provider, DeckRegistry registry, HostIdentity host, TimeProvider time, ILinkLog log)
    {
        _provider = provider;
        _registry = registry;
        _host = host;
        _time = time;
        _log = log;
    }

    public void Start()
    {
        _provider.DevicesChanged += QueueRescan;
        _timer = _time.CreateTimer(_ => QueueRescan(), null, LinkLimits.BluetoothRescanInterval, LinkLimits.BluetoothRescanInterval);
        QueueRescan();
    }

    /// <summary>System is going to sleep: let go of every deck. After resume they count as reconnected.</summary>
    public async Task SuspendAsync()
    {
        List<HostSession> sessions;
        lock (_gate)
        {
            _suspended = true;
            sessions = _decks.Values.Select(d => d.Session).OfType<HostSession>().ToList();
            _decks.Clear();
        }
        foreach (var session in sessions) session.Close(CloseReason.Requested);
        await Task.WhenAll(sessions.Select(s => s.Completion)).ConfigureAwait(false);
    }

    public void Resume()
    {
        lock (_gate) _suspended = false;
        QueueRescan();
    }

    /// <summary>For tests: runs one scan now.</summary>
    public Task RescanAsync() => ScanAsync();

    /// <summary>For tests and diagnostics.</summary>
    public BluetoothDeckState? StateOf(string deviceId)
    {
        lock (_gate) return _decks.TryGetValue(deviceId, out var entry) ? entry.State : null;
    }

    /// <summary>For tests and diagnostics: when a waiting deck is tried next.</summary>
    public DateTimeOffset? RetryAtOf(string deviceId)
    {
        lock (_gate) return _decks.TryGetValue(deviceId, out var entry) && entry.State == BluetoothDeckState.Waiting ? entry.RetryAt : null;
    }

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
                if (_suspended || _disposed) return;
            IReadOnlyList<BluetoothDeviceInfo> present;
            try
            {
                present = _provider.GetDevices();
                _listingFailedLogged = false;
            }
            catch (Exception ex) when (IsPlatformFailure(ex))
            {
                // Bluetooth missing or broken: keep what is open (its own loss notifications close it) and try later.
                if (!_listingFailedLogged) _log.Write(LogLevel.Info, $"bluetooth: listing devices failed ({ex.GetType().Name})");
                _listingFailedLogged = true;
                return;
            }

            var now = _time.GetUtcNow();
            var toOpen = new List<BluetoothDeviceInfo>();
            var toClose = new List<HostSession>();
            lock (_gate)
            {
                var connected = present.Where(d => d.IsConnected).GroupBy(d => d.Id, StringComparer.Ordinal)
                    .ToDictionary(g => g.Key, g => g.First(), StringComparer.Ordinal);
                foreach (var (id, entry) in _decks)
                {
                    if (connected.ContainsKey(id) || entry.State == BluetoothDeckState.Disconnected) continue;
                    // Disconnected (or unpaired): drop our use of it; the next connection is a fresh start.
                    if (entry.Session is { } session) toClose.Add(session);
                    entry.Session = null;
                    entry.State = BluetoothDeckState.Disconnected;
                }
                foreach (var gone in _decks.Where(d => d.Value.State == BluetoothDeckState.Disconnected && d.Value.Session is null
                                                       && !present.Any(p => p.Id == d.Key)).Select(d => d.Key).ToList())
                    _decks.Remove(gone);
                foreach (var device in connected.Values)
                {
                    if (!_decks.TryGetValue(device.Id, out var entry)) _decks[device.Id] = entry = new Entry();
                    var due = entry.State == BluetoothDeckState.Disconnected
                              || (entry.State == BluetoothDeckState.Waiting && now >= entry.RetryAt);
                    if (!due) continue;
                    entry.State = BluetoothDeckState.Opening;
                    toOpen.Add(device);
                }
            }
            foreach (var session in toClose) session.Close(CloseReason.ChannelClosed);
            foreach (var device in toOpen) await OpenAsync(device).ConfigureAwait(false);
        }
        finally
        {
            _scanLock.Release();
        }
    }

    private async Task OpenAsync(BluetoothDeviceInfo device)
    {
        var channel = new BluetoothEnvelopeChannel(device.Name, _log);
        IBluetoothConnection connection;
        try
        {
            using var timeout = new CancellationTokenSource(OpenTimeout);
            connection = await _provider.OpenAsync(device.Id, channel, timeout.Token).ConfigureAwait(false);
        }
        catch (Exception ex) when (IsPlatformFailure(ex))
        {
            _log.Write(LogLevel.Info, $"bluetooth {device.Name}: data service not available ({ex.GetType().Name}), retrying later");
            await channel.DisposeAsync().ConfigureAwait(false);
            SetWaiting(device.Id, LinkLimits.BluetoothRetry);
            return;
        }

        channel.Attach(connection);
        var session = new HostSession(channel, _host, _time, _log);
        _registry.Track(session);
        lock (_gate)
        {
            if (!_decks.TryGetValue(device.Id, out var entry) || entry.State != BluetoothDeckState.Opening || _suspended || _disposed)
            {
                // Disconnected, suspended or shut down while opening.
                _ = session.DisposeAsync().AsTask();
                return;
            }
            entry.State = BluetoothDeckState.Active;
            entry.Session = session;
        }
        _log.Write(LogLevel.Debug, $"bluetooth {device.Name}: subscribed");
        session.Start();
        _ = session.Completion.ContinueWith(t => OnSessionEnded(device.Id, session, t.Result), TaskScheduler.Default);
    }

    private void OnSessionEnded(string deviceId, HostSession session, CloseReason reason)
    {
        lock (_gate)
        {
            if (!_decks.TryGetValue(deviceId, out var entry) || entry.Session != session) return;
            entry.Session = null;
            entry.State = BluetoothDeckState.Waiting;
            // No Hello: unsubscribed (the channel is disposed), next try in 30 s or on reconnect (LINK.md). A link that
            // worked and then ended while the system kept the connection (deck hung, services changed) is retried sooner.
            var wait = reason == CloseReason.NoHello || session.Hello is null ? LinkLimits.BluetoothRetry : LinkLimits.BluetoothRetryAfterLoss;
            entry.RetryAt = _time.GetUtcNow() + wait;
            if (reason == CloseReason.NoHello)
                _log.Write(LogLevel.Info, $"bluetooth {session.Description}: no Hello, unsubscribed until it reconnects or {wait.TotalSeconds:0} s pass");
        }
        // The connection may already be gone; look again so a disconnect is noticed.
        QueueRescan();
    }

    private void SetWaiting(string deviceId, TimeSpan wait)
    {
        lock (_gate)
        {
            if (!_decks.TryGetValue(deviceId, out var entry) || entry.State != BluetoothDeckState.Opening) return;
            entry.State = BluetoothDeckState.Waiting;
            entry.RetryAt = _time.GetUtcNow() + wait;
        }
    }

    /// <summary>Exceptions a platform may throw for Bluetooth that is missing, off, busy or refused.</summary>
    private static bool IsPlatformFailure(Exception ex) =>
        ex is IOException or UnauthorizedAccessException or InvalidOperationException or OperationCanceledException
            or TimeoutException or NotSupportedException or PlatformNotSupportedException
            or System.Runtime.InteropServices.COMException or System.ComponentModel.Win32Exception;

    public async ValueTask DisposeAsync()
    {
        _provider.DevicesChanged -= QueueRescan;
        _timer?.Dispose();
        List<HostSession> sessions;
        lock (_gate)
        {
            _disposed = true;
            sessions = _decks.Values.Select(d => d.Session).OfType<HostSession>().ToList();
            _decks.Clear();
        }
        foreach (var session in sessions) await session.DisposeAsync().ConfigureAwait(false);
    }

    private sealed class Entry
    {
        public BluetoothDeckState State = BluetoothDeckState.Disconnected;
        public DateTimeOffset RetryAt;
        public HostSession? Session;
    }
}
