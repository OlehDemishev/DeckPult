using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;
using System.Security.Cryptography;
using DeckPult.Core.Link;

namespace DeckPult.Core.Wifi;

/// <summary>mDNS advertisement of <c>_deckpult._tcp</c> with TXT <c>id=&lt;host_id&gt;</c> (LINK.md, "Finding the host").</summary>
public interface IServiceAdvertiser
{
    /// <summary>Starts or replaces the advertisement. Must not throw; failures are logged by the implementation.</summary>
    void Advertise(string hostId, int port, IPAddress? address);

    void Withdraw();
}

public sealed class NoServiceAdvertiser : IServiceAdvertiser
{
    public void Advertise(string hostId, int port, IPAddress? address) { }
    public void Withdraw() { }
}

/// <summary>
/// Runs the Wi-Fi listener and the mDNS advertisement while at least one deck has a link key, and nothing otherwise.
/// A listener that cannot start or fails later is retried every 15 s while any deck has a key.
/// Hands authenticated links to sessions in the <see cref="DeckRegistry"/>. Closes a deck's Wi-Fi links when its key
/// is deleted.
/// </summary>
public sealed class WifiHost : IAsyncDisposable
{
    private readonly InvitedKeys _keys;
    private readonly DeckRegistry _registry;
    private readonly HostIdentity _host;
    private readonly IServiceAdvertiser _advertiser;
    private readonly Func<IPAddress?> _localAddress;
    private readonly WifiServerOptions _options;
    private readonly TimeProvider _time;
    private readonly ILinkLog _log;
    private readonly SemaphoreSlim _lock = new(1, 1);
    private readonly HashSet<HostSession> _sessions = [];
    private WifiLinkServer? _server;
    private ITimer? _retry;
    private bool _disposed;

    public WifiHost(ILinkKeyStore keys, DeckRegistry registry, HostIdentity host, IServiceAdvertiser advertiser,
        Func<IPAddress?> localAddress, WifiServerOptions options, TimeProvider time, ILinkLog log)
    {
        _keys = new InvitedKeys(keys);
        _registry = registry;
        _host = host;
        _advertiser = advertiser;
        _localAddress = localAddress;
        _options = options;
        _time = time;
        _log = log;
    }

    /// <summary>Retry interval for a listener that could not start or failed (no network at login, adapter reset).</summary>
    public static readonly TimeSpan ListenRetry = TimeSpan.FromSeconds(15);

    /// <summary>The listening port, or null while the listener is off.</summary>
    public int? Port => _server is { IsRunning: true } server ? server.Port : null;

    public void Start()
    {
        _keys.Changed += OnKeysChanged;
        NetworkChange.NetworkAddressChanged += OnNetworkChanged;
        // Cheap when everything is fine: UpdateAsync does nothing while the listener runs or no deck has a key.
        _retry = _time.CreateTimer(_ => _ = UpdateAsync(), null, ListenRetry, ListenRetry);
        OnKeysChanged();
    }

    /// <summary>Starts the listener if needed (the set-up window needs its port before the first key exists on the deck).</summary>
    /// <exception cref="SocketException">No port could be bound.</exception>
    public async Task<int> EnsureRunningAsync()
    {
        await _lock.WaitAsync().ConfigureAwait(false);
        try
        {
            ObjectDisposedException.ThrowIf(_disposed, this);
            await DropDeadServerAsync().ConfigureAwait(false);
            if (_server is null) StartServer();
            return _server!.Port;
        }
        finally
        {
            _lock.Release();
        }
    }

    /// <summary>Re-reads the keys: starts or stops the listener, drops links of decks without a key.</summary>
    public async Task UpdateAsync()
    {
        await _lock.WaitAsync().ConfigureAwait(false);
        try
        {
            if (_disposed) return;
            var withKey = _keys.DeviceIds.ToHashSet(StringComparer.Ordinal);
            foreach (var deck in _registry.Decks.Where(d => d.HasLink(LinkKind.Wifi) && !withKey.Contains(d.DeviceId)))
                _registry.CloseLinks(deck.DeviceId, LinkKind.Wifi);
            await DropDeadServerAsync().ConfigureAwait(false);
            if (withKey.Count > 0 && _server is null)
            {
                try
                {
                    StartServer();
                }
                catch (SocketException ex)
                {
                    _log.Write(LogLevel.Error, $"wifi: cannot listen ({ex.SocketErrorCode}), retrying in {ListenRetry.TotalSeconds:0} s");
                }
            }
            else if (withKey.Count == 0 && _server is not null)
            {
                await StopServerAsync().ConfigureAwait(false);
            }
        }
        finally
        {
            _lock.Release();
        }
    }

    private void StartServer()
    {
        var server = new WifiLinkServer(_keys, _options, _time, _log, OnAuthenticated);
        server.Start();
        server.Died += () => _ = UpdateAsync(); // one attempt right away, then every 15 s
        _server = server;
        _advertiser.Advertise(_host.HostId, server.Port, _localAddress());
    }

    /// <summary>Forgets a listener whose socket failed. Its authenticated links keep running.</summary>
    private async Task DropDeadServerAsync()
    {
        if (_server is not { IsRunning: false } dead) return;
        _server = null;
        _advertiser.Withdraw();
        await dead.DisposeAsync().ConfigureAwait(false);
    }

    /// <summary>Tests only: the current listener, to break it.</summary>
    internal WifiLinkServer? ServerForTests => _server;

    private async Task StopServerAsync()
    {
        _advertiser.Withdraw();
        var server = _server!;
        _server = null;
        await server.DisposeAsync().ConfigureAwait(false);
        List<HostSession> sessions;
        lock (_sessions) sessions = [.. _sessions];
        foreach (var session in sessions) session.Close(CloseReason.Requested);
    }

    /// <summary>Starts listening and makes a new web deck's id and key. <see cref="Withdraw"/> ends the invitation if nobody used it.</summary>
    /// <exception cref="SocketException">No port could be bound.</exception>
    public async Task<WebDeckInvitation> InviteAsync()
    {
        var id = WebDeckInvitation.NewDeviceId();
        var key = RandomNumberGenerator.GetBytes(WifiHandshake.KeyLength);
        _keys.Invite(id, key);
        try
        {
            return new WebDeckInvitation(id, await EnsureRunningAsync().ConfigureAwait(false), key);
        }
        catch
        {
            Withdraw(id);
            throw;
        }
    }

    /// <summary>The invitation of a web deck that connected before, to open it again on its device. Null without its key.</summary>
    public async Task<WebDeckInvitation?> InvitationAsync(string deviceId) =>
        _keys.Get(deviceId) is { } key ? new WebDeckInvitation(deviceId, await EnsureRunningAsync().ConfigureAwait(false), key) : null;

    public void Withdraw(string deviceId)
    {
        if (_keys.Withdraw(deviceId)) _ = UpdateAsync();
    }

    private void OnAuthenticated(WifiEnvelopeChannel channel)
    {
        try
        {
            _keys.Accept(channel.DeviceId);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or CryptographicException)
        {
            // It stays invited until the window closes or the app quits.
            _log.Write(LogLevel.Error, $"wifi: storing the key of a web deck failed ({ex.GetType().Name})");
        }
        var session = new HostSession(channel, _host, _time, _log, channel.DeviceId);
        _registry.Track(session);
        lock (_sessions) _sessions.Add(session);
        session.Start();
        _ = session.Completion.ContinueWith(_ =>
        {
            lock (_sessions) _sessions.Remove(session);
        }, TaskScheduler.Default);
    }

    private void OnKeysChanged() => _ = UpdateAsync();

    private void OnNetworkChanged(object? sender, EventArgs e)
    {
        // The advertised address may be stale now.
        if (_server is { } server) _advertiser.Advertise(_host.HostId, server.Port, _localAddress());
    }

    public async ValueTask DisposeAsync()
    {
        _keys.Changed -= OnKeysChanged;
        NetworkChange.NetworkAddressChanged -= OnNetworkChanged;
        _retry?.Dispose();
        await _lock.WaitAsync().ConfigureAwait(false);
        try
        {
            _disposed = true;
            if (_server is not null) await StopServerAsync().ConfigureAwait(false);
        }
        finally
        {
            _lock.Release();
        }
    }
}
