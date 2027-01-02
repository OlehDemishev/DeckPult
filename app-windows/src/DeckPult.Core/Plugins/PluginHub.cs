using System.Net;
using System.Net.Sockets;
using System.Net.WebSockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Threading.Channels;
using DeckPult.Core.Actions;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;
using DeckPult.Protocol;

namespace DeckPult.Core.Plugins;

/// <summary>
/// The WebSocket server plugins connect to (docs/PLUGINS.md, D-060, D-061), on 127.0.0.1 only. The first message must be
/// <c>register</c> with this run's token. A connection gets the settings and events of the plugins it registered and no
/// others, and can change only theirs. Thread-safe; events are raised outside the lock.
/// </summary>
public sealed class PluginHub : IAsyncDisposable
{
    private const int MaxMessageBytes = 4 * 1024 * 1024;
    private const int MaxHeadBytes = 16 * 1024;
    private const int MaxPlugins = 64;
    private const int MaxLabelBytes = 47;
    private const int MaxIdBytes = 23;
    private const int MaxValueTextBytes = 31;
    private static readonly TimeSpan RegisterTimeout = TimeSpan.FromSeconds(5);

    private readonly IDeckLinks _links;
    private readonly PluginSettings _settings;
    private readonly string _language;
    private readonly ILinkLog _log;
    private readonly object _gate = new();
    private readonly List<Session> _sessions = []; // in the order they came
    private readonly List<PluginRequest> _requests = [];
    private readonly List<AgentQuestion> _questions = [];
    private readonly CancellationTokenSource _stopped = new();
    private TcpListener? _listener;

    /// <param name="language">What the app shows its own texts in; plugins use it for the texts on tiles.</param>
    public PluginHub(IDeckLinks links, PluginSettings settings, string language, ILinkLog log)
    {
        _links = links;
        _settings = settings;
        _language = language;
        _log = log;
        Token = Convert.ToHexString(RandomNumberGenerator.GetBytes(32)).ToLowerInvariant();
    }

    public string Token { get; }

    public int Port { get; private set; }

    /// <summary>Why there are no plugins, if the app knows (<c>problem</c> of <c>plugins.list</c>).</summary>
    public Func<string?>? HostProblem { get; set; }

    /// <summary>A connection's plugins got their settings and can take events now.</summary>
    public event Action? Registered;

    /// <summary>A connection wants a page kept open on a deck, or (page null) no longer; deck null: the connection is gone.</summary>
    public event Action<object, string?, string?>? HoldPage;

    /// <summary><see cref="Requests"/> changed.</summary>
    public event Action? RequestsChanged;

    /// <summary><see cref="Questions"/> changed.</summary>
    public event Action? QuestionsChanged;

    /// <summary>A plugin's tile asks for the waiting question on this deck.</summary>
    public event Action<string>? OpenQuestion;

    /// <summary>What agents ask on this computer, oldest first (D-071).</summary>
    public IReadOnlyList<AgentQuestion> Questions
    {
        get { lock (_gate) return _questions.ToList(); }
    }

    /// <summary>What plugins wait on the user for, at most one each, the oldest first.</summary>
    public IReadOnlyList<PluginRequest> Requests
    {
        get { lock (_gate) return _requests.ToList(); }
    }

    /// <summary>Plugins of all connections, as they announced themselves.</summary>
    public JsonArray Manifests()
    {
        lock (_gate) return new JsonArray(_sessions.SelectMany(s => s.Plugins.Values).Select(m => (JsonNode)m.DeepClone()).ToArray());
    }

    public bool Connected
    {
        get { lock (_gate) return _sessions.Any(s => s.Authenticated); }
    }

    /// <exception cref="SocketException">No port to be had.</exception>
    public void Start()
    {
        if (_listener is not null) return;
        var listener = new TcpListener(IPAddress.Loopback, 0);
        listener.Start();
        Port = ((IPEndPoint)listener.LocalEndpoint).Port;
        _listener = listener;
        _ = AcceptLoopAsync(listener);
    }

    public ValueTask DisposeAsync()
    {
        _stopped.Cancel();
        _listener?.Stop();
        List<Session> open;
        lock (_gate) open = _sessions.ToList();
        foreach (var session in open) session.Close();
        return ValueTask.CompletedTask;
    }

    // ---- settings ----

    public static bool IsValidPluginId(string? id) =>
        id is { Length: >= 1 and <= 48 } && id.All(c => char.IsAsciiLetterOrDigit(c) || c is '-' or '_' or '.');

    /// <summary>What the editor may see. Fields whose name starts with <c>_</c> stay between the plugin and the store (Matter keys).</summary>
    public JsonObject EditorSettings(string pluginId)
    {
        lock (_gate) return WithoutPrivate(_settings.Get(pluginId));
    }

    /// <summary>Changes from the editor; private fields among them are ignored.</summary>
    public JsonObject SaveEditorSettings(string pluginId, JsonObject changes) => WithoutPrivate(SaveSettings(pluginId, WithoutPrivate(changes)));

    /// <summary>Fields that are not among the changes stay as they are: the editor and the plugin may save at the same time.</summary>
    /// <exception cref="BridgeException">Bad id, or not saved.</exception>
    public JsonObject SaveSettings(string pluginId, JsonObject changes)
    {
        if (!IsValidPluginId(pluginId)) throw new BridgeException(BridgeError.BadRequest, "bad pluginId");
        lock (_gate)
        {
            JsonObject all;
            try
            {
                all = _settings.Merge(pluginId, changes);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or CryptographicException)
            {
                throw new BridgeException(BridgeError.Storage, $"cannot save plugin settings ({ex.GetType().Name})");
            }
            // Queued under the lock: the plugin sees saves in their order.
            SendLocked(pluginId, new JsonObject { ["event"] = "settingsChanged", ["pluginId"] = pluginId, ["settings"] = all.DeepClone() });
            return all;
        }
    }

    private static JsonObject WithoutPrivate(JsonObject settings) =>
        new(settings.Where(f => !f.Key.StartsWith('_')).Select(f => KeyValuePair.Create(f.Key, f.Value?.DeepClone())));

    // ---- host -> plugins ----

    /// <param name="name"><c>keyDown</c>, <c>keyLong</c>, <c>keyUp</c>, <c>willAppear</c> or <c>willDisappear</c>.</param>
    public void DispatchKey(string name, string deviceId, string pageId, string keyId, HostAction action)
    {
        var message = Event(name, deviceId, pageId, keyId, action);
        lock (_gate) SendLocked(action.PluginId, message);
    }

    public void DispatchEncoder(string deviceId, string pageId, string keyId, HostAction action, int delta, int layer, bool pressed)
    {
        var message = Event("encoder", deviceId, pageId, keyId, action);
        message["delta"] = delta;
        message["layer"] = layer;
        message["pressed"] = pressed;
        lock (_gate) SendLocked(action.PluginId, message);
    }

    private static JsonObject Event(string name, string deviceId, string pageId, string keyId, HostAction action) => new()
    {
        ["event"] = name,
        ["deviceId"] = deviceId,
        ["pageId"] = pageId,
        ["keyId"] = keyId,
        ["pluginId"] = action.PluginId,
        ["actionId"] = action.ActionId,
        ["params"] = action.PluginParams?.DeepClone() ?? new JsonObject(),
    };

    /// <summary>
    /// Answers a request that was shown, if it is still the one waiting. The plugin ignores an answer to a request that
    /// has gone meanwhile.
    /// </summary>
    public void Answer(PluginRequest request, bool allow)
    {
        lock (_gate)
        {
            // Shown once: the plugin sends what waits next.
            if (_requests.RemoveAll(r => r.PluginId == request.PluginId && r.RequestId == request.RequestId) == 0) return;
            SendLocked(request.PluginId, new JsonObject
            {
                ["event"] = "answerRequest",
                ["pluginId"] = request.PluginId,
                ["requestId"] = request.RequestId,
                ["verdict"] = allow ? "allow" : "deny",
            });
        }
        RequestsChanged?.Invoke();
    }

    private void SendLocked(string pluginId, JsonObject message)
    {
        // Before `registered` events would reach plugins that have not started.
        foreach (var session in _sessions.Where(s => s.Ready && s.Plugins.ContainsKey(pluginId))) session.Send(message);
    }

    // ---- connections ----

    private async Task AcceptLoopAsync(TcpListener listener)
    {
        while (!_stopped.IsCancellationRequested)
        {
            TcpClient client;
            try
            {
                client = await listener.AcceptTcpClientAsync(_stopped.Token).ConfigureAwait(false);
            }
            catch (Exception ex) when (ex is OperationCanceledException or ObjectDisposedException or InvalidOperationException)
            {
                return;
            }
            catch (SocketException)
            {
                continue; // that one connection failed
            }
            _ = ServeAsync(client);
        }
    }

    private async Task ServeAsync(TcpClient client)
    {
        Session? session = null;
        using var closing = CancellationTokenSource.CreateLinkedTokenSource(_stopped.Token);
        try
        {
            using (client)
            {
                client.NoDelay = true;
                var stream = client.GetStream();
                using var early = CancellationTokenSource.CreateLinkedTokenSource(closing.Token);
                early.CancelAfter(RegisterTimeout);
                var head = await WebSocketUpgrade.ReadHeadAsync(stream, MaxHeadBytes, early.Token).ConfigureAwait(false);
                if (head is null) return;
                var outcome = WebSocketUpgrade.Check(head, "/", out var key);
                if (outcome != UpgradeOutcome.Accept)
                {
                    await stream.WriteAsync(WebSocketUpgrade.Refusal(outcome), early.Token).ConfigureAwait(false);
                    return;
                }
                await stream.WriteAsync(WebSocketUpgrade.SwitchingProtocols(key!), early.Token).ConfigureAwait(false);
                using var socket = WebSocket.CreateFromStream(stream, new WebSocketCreationOptions { IsServer = true, KeepAliveInterval = TimeSpan.Zero });
                session = new Session(closing);
                lock (_gate) _sessions.Add(session);

                if (await ReceiveAsync(socket, early.Token).ConfigureAwait(false) is not { } first || !Register(session, first))
                {
                    _log.Write(LogLevel.Warning, "plugin connection refused: no register message with the right token");
                    return;
                }
                var writing = WriteLoopAsync(socket, session, closing.Token);
                Registered?.Invoke();
                while (await ReceiveAsync(socket, closing.Token).ConfigureAwait(false) is { } message)
                {
                    if (!Handle(session, message)) break;
                }
                closing.Cancel();
                await writing.ConfigureAwait(false);
            }
        }
        catch (Exception ex) when (ex is OperationCanceledException or IOException or WebSocketException or SocketException
                                       or InvalidDataException or ObjectDisposedException)
        {
            // Gone, or not a plugin.
        }
        catch (Exception ex)
        {
            _log.Write(LogLevel.Error, $"plugin connection failed ({ex.GetType().Name})");
        }
        finally
        {
            closing.Cancel(); // ends the write loop too
            if (session is not null) Closed(session);
        }
    }

    private void Closed(Session session)
    {
        bool waited;
        lock (_gate)
        {
            _sessions.Remove(session);
            if (session.Asks) _questions.Clear();
            // Nobody is left to answer what its plugins asked.
            waited = _requests.RemoveAll(r => session.Plugins.ContainsKey(r.PluginId)) > 0;
        }
        if (waited) RequestsChanged?.Invoke();
        HoldPage?.Invoke(session, null, null);
    }

    /// <summary>One text message as a JSON object (empty if it is not one), or null when the peer closed.</summary>
    private static async Task<JsonObject?> ReceiveAsync(WebSocket socket, CancellationToken ct)
    {
        using var message = new MemoryStream();
        var buffer = new byte[16 * 1024];
        while (true)
        {
            var result = await socket.ReceiveAsync(buffer, ct).ConfigureAwait(false);
            if (result.MessageType == WebSocketMessageType.Close) return null;
            if (result.MessageType != WebSocketMessageType.Text || message.Length + result.Count > MaxMessageBytes)
                throw new InvalidDataException("not a plugin message");
            message.Write(buffer, 0, result.Count);
            if (!result.EndOfMessage) continue;
            try
            {
                var json = JsonNode.Parse(new ReadOnlySpan<byte>(message.GetBuffer(), 0, (int)message.Length)) as JsonObject;
                _ = json?.Count; // reads the object: a name given twice throws here and not somewhere later
                return json ?? new JsonObject();
            }
            catch (Exception ex) when (ex is JsonException or ArgumentException)
            {
                return new JsonObject();
            }
        }
    }

    private static async Task WriteLoopAsync(WebSocket socket, Session session, CancellationToken ct)
    {
        try
        {
            await foreach (var text in session.Outgoing.ReadAllAsync(ct).ConfigureAwait(false))
                await socket.SendAsync(Encoding.UTF8.GetBytes(text), WebSocketMessageType.Text, true, ct).ConfigureAwait(false);
        }
        catch (Exception ex) when (ex is OperationCanceledException or IOException or WebSocketException or ObjectDisposedException)
        {
            session.Close();
        }
    }

    private bool Register(Session session, JsonObject message)
    {
        if (PluginRequest.Text(message, "event") != "register" || PluginRequest.Text(message, "token") is not { } token
            || !CryptographicOperations.FixedTimeEquals(Encoding.UTF8.GetBytes(token), Encoding.UTF8.GetBytes(Token))) return false;
        lock (_gate)
        {
            // A plugin id belongs to the connection that announced it first, or another one could ask for its settings.
            foreach (var manifest in (message["plugins"] as JsonArray ?? []).Take(MaxPlugins).OfType<JsonObject>())
            {
                var id = PluginRequest.Text(manifest, "id");
                if (!IsValidPluginId(id) || _sessions.Any(s => s.Plugins.ContainsKey(id!)))
                {
                    _log.Write(LogLevel.Warning, "plugin ignored: its id is invalid or taken");
                    continue;
                }
                session.Plugins.Add(id!, (JsonObject)manifest.DeepClone());
            }
            var settings = new JsonObject();
            foreach (var id in session.Plugins.Keys.Where(_settings.Has)) settings[id] = _settings.Get(id);
            session.Send(new JsonObject
            {
                ["event"] = "registered",
                ["features"] = new JsonArray("questions"),
                ["language"] = _language,
                ["devices"] = new JsonArray(_links.Decks.Select(d => (JsonNode)new JsonObject { ["deviceId"] = d.DeviceId, ["name"] = d.DeviceId }).ToArray()),
                ["settings"] = settings,
            });
            session.Authenticated = session.Ready = true;
        }
        return true;
    }

    // ---- plugins -> host ----

    /// <summary>False ends the connection.</summary>
    private bool Handle(Session session, JsonObject message)
    {
        var deviceId = PluginRequest.Text(message, "deviceId");
        var pageId = PluginRequest.Text(message, "pageId");
        var pluginId = PluginRequest.Text(message, "pluginId");
        var own = pluginId is not null && session.Plugins.ContainsKey(pluginId); // written before the first message only
        switch (PluginRequest.Text(message, "event"))
        {
            case "register":
                _log.Write(LogLevel.Warning, "plugin connection closed: it registered twice");
                return false;
            case "setTile" when deviceId is not null && pageId is not null && PluginRequest.Text(message, "keyId") is { } keyId:
                Send(deviceId, new Envelope { TileUpdate = Tile(pageId, keyId, message) });
                break;
            case "switchPage" when deviceId is not null && pageId is not null:
                Send(deviceId, new Envelope { ActivePage = new ActivePage { PageId = pageId } });
                break;
            case "holdPage" when deviceId is not null:
                HoldPage?.Invoke(session, deviceId, pageId);
                break;
            case "saveSettings" when own && message["settings"] is JsonObject settings:
                try
                {
                    SaveSettings(pluginId!, settings);
                }
                catch (BridgeException ex)
                {
                    _log.Write(LogLevel.Error, $"settings of plugin {pluginId} not saved: {ex.Detail}");
                }
                break;
            case "request" when own:
            {
                var request = PluginRequest.FromJson(pluginId!, message["request"] as JsonObject);
                lock (_gate)
                {
                    var at = _requests.FindIndex(r => r.PluginId == pluginId);
                    if (at >= 0 && request is not null) _requests[at] = request;
                    else if (at >= 0) _requests.RemoveAt(at);
                    else if (request is not null) _requests.Add(request);
                    else break;
                }
                RequestsChanged?.Invoke();
                break;
            }
            // Only the Claude Code plugin asks; its list replaces the one before.
            case "questions" when pluginId == "claude-code" && own && message["questions"] is JsonArray list:
                lock (_gate)
                {
                    _questions.Clear();
                    _questions.AddRange(list.Select(q => AgentQuestion.FromJson(q as JsonObject)).OfType<AgentQuestion>().Take(32));
                    session.Asks = true;
                }
                QuestionsChanged?.Invoke();
                break;
            case "openQuestion" when own && deviceId is not null:
                OpenQuestion?.Invoke(deviceId);
                break;
        }
        return true;
    }

    private static TileUpdate Tile(string pageId, string keyId, JsonObject message)
    {
        var update = new TileUpdate { PageId = pageId, KeyId = keyId };
        // The deck's fields are limited in bytes, and it drops a message with a longer one.
        if (PluginRequest.Text(message, "label") is { } label) update.Label = Utf8Text.Truncate(label, MaxLabelBytes);
        if (PluginRequest.Text(message, "iconId") is { } icon) update.IconId = Utf8Text.Truncate(icon, MaxIdBytes);
        if (PluginRequest.Text(message, "valueText") is { } value) update.ValueText = Utf8Text.Truncate(value, MaxValueTextBytes);
        if (Number(message, "bgColor") is { } color && color is >= 0 and <= uint.MaxValue && Math.Floor(color) == color) update.BgColor = (uint)color;
        if (Number(message, "progress") is { } progress) update.Progress = (float)Math.Clamp(progress, 0, 1);
        if (message["toggleState"] is JsonValue on && on.GetValueKind() is JsonValueKind.True or JsonValueKind.False)
            update.ToggleState = message["toggleState"]!.GetValue<bool>();
        return update;
    }

    private static double? Number(JsonObject json, string name) =>
        json[name] is JsonValue v && v.GetValueKind() == JsonValueKind.Number && v.TryGetValue<double>(out var n) && double.IsFinite(n) ? n : null;

    /// <summary>Not awaited: the message is queued in order before this returns, and a slow deck must not hold up the plugins.</summary>
    private void Send(string deviceId, Envelope body) => _ = _links.SendTrackedAsync(deviceId, body);

    private sealed class Session(CancellationTokenSource closing)
    {
        private readonly Channel<string> _outgoing = Channel.CreateUnbounded<string>(new UnboundedChannelOptions { SingleReader = true });

        public Dictionary<string, JsonObject> Plugins { get; } = new(StringComparer.Ordinal);
        public bool Authenticated { get; set; }
        /// <summary>The questions in the list are this connection's.</summary>
        public bool Asks { get; set; }
        /// <summary><c>registered</c> is on its way.</summary>
        public bool Ready { get; set; }
        public ChannelReader<string> Outgoing => _outgoing.Reader;

        public void Send(JsonObject message) => _outgoing.Writer.TryWrite(message.ToJsonString());

        public void Close()
        {
            try
            {
                closing.Cancel();
            }
            catch (ObjectDisposedException)
            {
                // Closed already.
            }
        }
    }
}
