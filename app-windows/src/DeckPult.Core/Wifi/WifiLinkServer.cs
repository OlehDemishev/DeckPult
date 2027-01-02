using System.Collections.Concurrent;
using System.Net;
using System.Net.Sockets;
using System.Net.WebSockets;
using System.Security.Cryptography;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using Google.Protobuf;

namespace DeckPult.Core.Wifi;

public sealed class WifiServerOptions
{
    /// <summary><see cref="IPAddress.Any"/> in the app; loopback in tests.</summary>
    public IPAddress BindAddress { get; init; } = IPAddress.Any;

    /// <summary>Tried in order; 0 means "any free port". Default: 47800, nine neighbours, then any.</summary>
    public IReadOnlyList<int> Ports { get; init; } =
        [.. Enumerable.Range(LinkLimits.WifiDefaultPort, 10), 0];

    public int MaxUnauthenticated { get; init; } = LinkLimits.WifiMaxUnauthenticated;
    public TimeSpan AuthTimeout { get; init; } = LinkLimits.WifiAuthTimeout;
    public int MaxRequestHeadBytes { get; init; } = 8 * 1024;

    /// <summary>The page of the web deck, handed out on the same port; null: none, and no web page may connect.</summary>
    public WebDeckFiles? WebDeck { get; init; }
}

/// <summary>
/// The Wi-Fi side of LINK.md: a WebSocket server on a plain <see cref="TcpListener"/> (no admin rights, no URL
/// reservation), path <c>/deck</c> only, no <c>Origin</c>, at most 8 connections that have not authenticated, 5 s to
/// authenticate, then the "DPW1" handshake and AES-GCM packets. There is no unencrypted mode.
/// </summary>
public sealed class WifiLinkServer : IAsyncDisposable
{
    private readonly ILinkKeyStore _keys;
    private readonly WifiServerOptions _options;
    private readonly TimeProvider _time;
    private readonly ILinkLog _log;
    private readonly Action<WifiEnvelopeChannel> _onAuthenticated;
    private readonly ConcurrentDictionary<TcpClient, byte> _pending = new();
    private readonly CancellationTokenSource _stop = new();
    private TcpListener? _listener;
    private Task? _acceptLoop;
    private int _unauthenticated;

    /// <param name="onAuthenticated">Gets each authenticated link; the receiver owns it from then on.</param>
    public WifiLinkServer(ILinkKeyStore keys, WifiServerOptions options, TimeProvider time, ILinkLog log,
        Action<WifiEnvelopeChannel> onAuthenticated)
    {
        _keys = keys;
        _options = options;
        _time = time;
        _log = log;
        _onAuthenticated = onAuthenticated;
    }

    public int Port { get; private set; }

    /// <summary>False once stopped or once the listening socket failed; the owner then starts a new server.</summary>
    public bool IsRunning => _listener is not null && !_stop.IsCancellationRequested && !_died;

    /// <summary>The listening socket failed (not raised for a normal stop).</summary>
    public event Action? Died;

    private volatile bool _died;

    /// <summary>Tests only: makes the listening socket fail as a dead network stack would.</summary>
    internal void BreakListenerForTests() => _listener?.Stop();

    /// <summary>Connections accepted but not yet authenticated (tests).</summary>
    public int UnauthenticatedCount => Volatile.Read(ref _unauthenticated);

    /// <summary>Binds to the first free port of <see cref="WifiServerOptions.Ports"/> and starts accepting.</summary>
    /// <exception cref="SocketException">No port could be bound.</exception>
    public void Start()
    {
        SocketException? last = null;
        foreach (var port in _options.Ports)
        {
            var listener = new TcpListener(_options.BindAddress, port);
            // Windows: no other process may bind the same port alongside us (SO_EXCLUSIVEADDRUSE).
            if (OperatingSystem.IsWindows()) listener.ExclusiveAddressUse = true;
            try
            {
                listener.Start();
            }
            catch (SocketException ex)
            {
                last = ex;
                listener.Stop();
                continue;
            }
            _listener = listener;
            Port = ((IPEndPoint)listener.LocalEndpoint).Port;
            _log.Write(LogLevel.Info, $"wifi: listening on port {Port}");
            _acceptLoop = Task.Run(AcceptLoopAsync);
            return;
        }
        throw last ?? new SocketException((int)SocketError.AddressAlreadyInUse);
    }

    private async Task AcceptLoopAsync()
    {
        while (!_stop.IsCancellationRequested)
        {
            TcpClient client;
            try
            {
                client = await _listener!.AcceptTcpClientAsync(_stop.Token).ConfigureAwait(false);
            }
            catch (OperationCanceledException)
            {
                return;
            }
            catch (Exception ex) when (ex is ObjectDisposedException or InvalidOperationException
                                           || ex is SocketException { SocketErrorCode: not (SocketError.ConnectionReset
                                               or SocketError.ConnectionAborted or SocketError.Interrupted) })
            {
                if (_stop.IsCancellationRequested) return;
                _died = true;
                _log.Write(LogLevel.Warning, $"wifi: listener on port {Port} failed ({ex.GetType().Name})");
                try
                {
                    Died?.Invoke();
                }
                catch (Exception handlerError)
                {
                    _log.Write(LogLevel.Error, $"wifi: Died handler threw {handlerError.GetType().Name}");
                }
                return;
            }
            catch (SocketException ex)
            {
                _log.Write(LogLevel.Debug, $"wifi: accept failed ({ex.SocketErrorCode})");
                continue;
            }

            if (Interlocked.Increment(ref _unauthenticated) > _options.MaxUnauthenticated)
            {
                Interlocked.Decrement(ref _unauthenticated);
                _log.Write(LogLevel.Debug, "wifi: too many unauthenticated connections, refused one");
                client.Client.LingerState = new LingerOption(true, 0);
                client.Dispose();
                continue;
            }
            _pending[client] = 0;
            _ = Task.Run(() => HandleAsync(client));
        }
    }

    private async Task HandleAsync(TcpClient client)
    {
        var remote = client.Client.RemoteEndPoint?.ToString() ?? "?";
        WebSocket? socket = null;
        var authenticated = false;
        using var deadline = new CancellationTokenSource(_options.AuthTimeout, _time);
        using var linked = CancellationTokenSource.CreateLinkedTokenSource(deadline.Token, _stop.Token);
        var token = linked.Token;
        try
        {
            client.NoDelay = true;
            var stream = client.GetStream();
            var head = await WebSocketUpgrade.ReadHeadAsync(stream, _options.MaxRequestHeadBytes, token).ConfigureAwait(false);
            if (head is null) return;
            var outcome = WebSocketUpgrade.Check(head, LinkLimits.WifiPath, out var wsKey, out var page, _options.WebDeck is not null);
            if (outcome == UpgradeOutcome.Page)
            {
                await stream.WriteAsync(_options.WebDeck!.Response(page), token).ConfigureAwait(false);
                return;
            }
            if (outcome != UpgradeOutcome.Accept)
            {
                _log.Write(LogLevel.Debug, $"wifi {remote}: refused ({outcome})");
                await stream.WriteAsync(WebSocketUpgrade.Refusal(outcome), token).ConfigureAwait(false);
                return;
            }
            await stream.WriteAsync(WebSocketUpgrade.SwitchingProtocols(wsKey!), token).ConfigureAwait(false);
            socket = WebSocket.CreateFromStream(stream, new WebSocketCreationOptions
            {
                IsServer = true,
                KeepAliveInterval = TimeSpan.Zero, // the session's own Ping/Pong keeps the link alive
            });

            var buffer = new byte[PacketCipher.MaxPacketLength + 1];
            var length = await WebSocketUpgrade.ReceiveMessageAsync(socket, buffer, WifiHandshake.MaxDeckHelloLength, token).ConfigureAwait(false);
            if (length < 0 || !WifiHandshake.TryParseDeckHello(buffer.AsSpan(0, length), out var deviceId, out var nonceDeck))
            {
                _log.Write(LogLevel.Debug, $"wifi {remote}: malformed handshake");
                return;
            }
            // An unknown deck gets the same second message as a known one and is dropped at its first packet, so
            // nobody can find out which decks are registered (LINK.md). A random key stands in for the missing one.
            var linkKey = _keys.Get(deviceId);
            var known = linkKey is not null;
            linkKey ??= RandomNumberGenerator.GetBytes(WifiHandshake.KeyLength);

            var nonceHost = RandomNumberGenerator.GetBytes(WifiHandshake.NonceLength);
            PacketCipher receive, send;
            try
            {
                receive = new PacketCipher(WifiHandshake.DeriveKey(linkKey, nonceDeck, nonceHost, WifiHandshake.DeckToHost, deviceId));
                send = new PacketCipher(WifiHandshake.DeriveKey(linkKey, nonceDeck, nonceHost, WifiHandshake.HostToDeck, deviceId));
            }
            finally
            {
                CryptographicOperations.ZeroMemory(linkKey);
            }
            try
            {
                await socket.SendAsync(WifiHandshake.EncodeHostHello(nonceHost), WebSocketMessageType.Binary, true, token).ConfigureAwait(false);
                length = await WebSocketUpgrade.ReceiveMessageAsync(socket, buffer, PacketCipher.MaxPacketLength, token).ConfigureAwait(false);
                var first = length < 0 ? null : receive.Open(buffer.AsSpan(0, length));
                if (!known || first is null || !IsHelloFrom(first, deviceId))
                {
                    _log.Write(LogLevel.Info, known
                        ? $"wifi {remote}: authentication failed for {deviceId}"
                        : $"wifi {remote}: unknown deck {Printable(deviceId)}");
                    receive.Dispose();
                    send.Dispose();
                    return;
                }
                authenticated = true;
                Interlocked.Decrement(ref _unauthenticated);
                _pending.TryRemove(client, out _); // owned by its session from now on
                _log.Write(LogLevel.Debug, $"wifi {remote}: authenticated {deviceId}");
                var channel = new WifiEnvelopeChannel(client, socket, receive, send, deviceId, remote, first);
                _onAuthenticated(channel);
            }
            catch
            {
                if (!authenticated)
                {
                    receive.Dispose();
                    send.Dispose();
                }
                throw;
            }
        }
        catch (Exception ex) when (ex is OperationCanceledException or IOException or WebSocketException
                                       or InvalidDataException or SocketException or ObjectDisposedException)
        {
            if (!authenticated)
                _log.Write(LogLevel.Debug, $"wifi {remote}: dropped before authentication ({ex.GetType().Name})");
        }
        finally
        {
            if (!authenticated)
            {
                Interlocked.Decrement(ref _unauthenticated);
                _pending.TryRemove(client, out _);
                socket?.Abort();
                socket?.Dispose();
                client.Dispose();
            }
        }
    }

    private static bool IsHelloFrom(byte[] envelopeBytes, string deviceId)
    {
        try
        {
            var envelope = Envelope.Parser.ParseFrom(envelopeBytes);
            return envelope.BodyCase == Envelope.BodyOneofCase.Hello && envelope.Hello.DeviceId == deviceId;
        }
        catch (InvalidProtocolBufferException)
        {
            return false;
        }
    }

    /// <summary>Device ids from strangers go to the log only as printable ASCII.</summary>
    private static string Printable(string text) =>
        new(text.Take(64).Select(c => c is >= ' ' and <= '~' ? c : '?').ToArray());

    public async ValueTask DisposeAsync()
    {
        if (_stop.IsCancellationRequested) return;
        _stop.Cancel();
        _listener?.Stop();
        if (_acceptLoop is not null) await _acceptLoop.ConfigureAwait(false);
        // Only connections still in the handshake; authenticated links belong to their sessions.
        foreach (var client in _pending.Keys) client.Dispose();
        _log.Write(LogLevel.Info, "wifi: listener stopped");
    }
}

/// <summary>An authenticated, encrypted Wi-Fi link (LINK.md): one packet per binary WebSocket message.</summary>
public sealed class WifiEnvelopeChannel : IEnvelopeChannel
{
    private readonly TcpClient _client;
    private readonly WebSocket _socket;
    private readonly PacketCipher _receive;
    private readonly PacketCipher _send;
    private readonly byte[] _buffer = new byte[PacketCipher.MaxPacketLength + 1];
    private byte[]? _first;
    private int _disposed;

    internal WifiEnvelopeChannel(TcpClient client, WebSocket socket, PacketCipher receive, PacketCipher send,
        string deviceId, string remote, byte[] firstEnvelope)
    {
        _client = client;
        _socket = socket;
        _receive = receive;
        _send = send;
        _first = firstEnvelope;
        DeviceId = deviceId;
        Description = remote;
    }

    public LinkKind Kind => LinkKind.Wifi;
    public string Description { get; }

    /// <summary>Authenticated in the handshake; the session's Hello must carry the same id.</summary>
    public string DeviceId { get; }

    public async ValueTask<byte[]?> ReceiveAsync(CancellationToken cancellationToken)
    {
        if (Interlocked.Exchange(ref _first, null) is { } first) return first;
        int length;
        try
        {
            length = await WebSocketUpgrade.ReceiveMessageAsync(_socket, _buffer, PacketCipher.MaxPacketLength, cancellationToken).ConfigureAwait(false);
        }
        catch (InvalidDataException)
        {
            return null; // text or oversized: ends the connection
        }
        if (length < 0) return null;
        // Undecryptable, replayed or reordered: ends the connection, no reason given.
        return _receive.Open(_buffer.AsSpan(0, length));
    }

    public async ValueTask SendAsync(ReadOnlyMemory<byte> envelope, CancellationToken cancellationToken)
    {
        var packet = _send.Seal(envelope.Span);
        await _socket.SendAsync(packet, WebSocketMessageType.Binary, true, cancellationToken).ConfigureAwait(false);
    }

    public ValueTask DisposeAsync()
    {
        if (Interlocked.Exchange(ref _disposed, 1) != 0) return ValueTask.CompletedTask;
        _socket.Abort();
        _socket.Dispose();
        _client.Dispose();
        _receive.Dispose();
        _send.Dispose();
        return ValueTask.CompletedTask;
    }
}
