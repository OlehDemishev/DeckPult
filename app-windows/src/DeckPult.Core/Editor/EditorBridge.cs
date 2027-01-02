using System.Text.Json;
using System.Text.Json.Nodes;
using DeckPult.Core.Actions;
using DeckPult.Core.Display;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Core.Plugins;
using DeckPult.Protocol;

namespace DeckPult.Core.Editor;

/// <summary>What <c>app.info</c> answers.</summary>
public sealed record AppInfo(string Platform, string AppVersion, string Language);

/// <summary>
/// The app's end of the editor bridge (docs/EDITOR.md, "Bridge"): JSON text requests in, responses and events out.
/// Knows nothing of the web view; the window passes texts in and posts what comes out. Params are checked strictly:
/// an unknown or missing param, or one of the wrong type, is <c>bad_request</c>. Events before <c>app.info</c> was
/// answered are dropped (the editor asks for the state first). Thread-safe; <c>post</c> is called from any thread.
/// </summary>
public sealed class EditorBridge : IDisposable
{
    /// <summary>Longest request accepted (a layout of 32 full pages is far below).</summary>
    public const int MaxRequestChars = 4 * 1024 * 1024;

    private readonly LayoutSync _sync;
    private readonly ActionEngine? _actions;
    private readonly PluginHub? _plugins;
    private readonly DeckDisplayService? _display;
    private readonly TileMemory? _tiles;
    /// <summary>The deck whose live values the preview shows.</summary>
    private volatile string? _watched;
    private int _tilesDue;
    private readonly Func<IReadOnlyList<InstalledAppInfo>> _listApps;
    private readonly AppInfo _info;
    private readonly Action<string> _post;
    private readonly ILinkLog _log;
    private volatile bool _infoAnswered;
    private volatile string? _selected;

    public EditorBridge(LayoutSync sync, AppInfo info, Action<string> post, ILinkLog log,
        ActionEngine? actions = null, Func<IReadOnlyList<InstalledAppInfo>>? listApps = null, PluginHub? plugins = null,
        DeckDisplayService? display = null, TileMemory? tiles = null)
    {
        _tiles = tiles;
        if (tiles is not null) tiles.Changed += OnTilesChanged;
        _display = display;
        if (display is not null) display.AppearanceChanged += OnDevicesChanged;
        _sync = sync;
        _actions = actions;
        _plugins = plugins;
        _listApps = listApps ?? (() => []);
        _info = info;
        _post = post;
        _log = log;
        _sync.DevicesChanged += OnDevicesChanged;
        _sync.SyncChanged += OnSyncChanged;
        _sync.LayoutChanged += OnLayoutChanged;
    }

    public void Dispose()
    {
        _sync.DevicesChanged -= OnDevicesChanged;
        _sync.SyncChanged -= OnSyncChanged;
        _sync.LayoutChanged -= OnLayoutChanged;
        if (_display is not null) _display.AppearanceChanged -= OnDevicesChanged;
        if (_tiles is not null) _tiles.Changed -= OnTilesChanged;
    }

    /// <summary>The page is (re)loading: no events until it asked for <c>app.info</c> again.</summary>
    public void Reset()
    {
        _infoAnswered = false;
        _watched = null;
    }

    /// <summary>The user chose a deck in the app's menu.</summary>
    public void SelectDevice(string deviceId)
    {
        if (!SessionCore.IsWellFormedDeviceId(deviceId)) return;
        _selected = deviceId;
        SendEvent("device.select", new JsonObject { ["deviceId"] = deviceId });
    }

    /// <summary>Handles one message from the editor; the response is posted when ready (requests may overlap).</summary>
    public void Receive(string text) => _ = HandleAsync(text);

    /// <summary>As <see cref="Receive"/>, completing once the response was posted.</summary>
    public async Task HandleAsync(string text)
    {
        if (text.Length > MaxRequestChars)
        {
            _log.Write(LogLevel.Warning, "editor: request too long, dropped");
            return;
        }
        JsonObject request;
        try
        {
            if (JsonNode.Parse(text) is not JsonObject obj)
            {
                _log.Write(LogLevel.Warning, "editor: message is not a JSON object, dropped");
                return;
            }
            request = obj;
        }
        catch (JsonException)
        {
            _log.Write(LogLevel.Warning, "editor: message is not JSON, dropped");
            return;
        }
        if (request["id"] is not JsonValue idValue || idValue.GetValueKind() != JsonValueKind.Number
            || !idValue.TryGetValue<long>(out var id))
        {
            _log.Write(LogLevel.Warning, "editor: request without a numeric id, dropped");
            return;
        }
        var method = request["method"] is JsonValue m && m.TryGetValue<string>(out var name) ? name : null;
        JsonNode response;
        try
        {
            if (request.Any(p => p.Key is not ("id" or "method" or "params")) || method is null)
                throw new BridgeException(BridgeError.BadRequest, "malformed request");
            var parameters = request["params"] switch
            {
                null => new JsonObject(),
                JsonObject o => o,
                _ => throw new BridgeException(BridgeError.BadRequest, "params is not an object"),
            };
            var result = await DispatchAsync(method, new Params(parameters)).ConfigureAwait(false);
            response = new JsonObject { ["id"] = id, ["result"] = result };
            if (method == "app.info") _infoAnswered = true;
        }
        catch (BridgeException ex)
        {
            if (ex.Code is not (BridgeError.NotFound or BridgeError.Busy))
                _log.Write(LogLevel.Info, $"editor: {method ?? "?"} refused: {ex.Code} ({ex.Detail})");
            var error = new JsonObject { ["code"] = ex.Code };
            if (ex.Detail is not null) error["detail"] = ex.Detail;
            response = new JsonObject { ["id"] = id, ["error"] = error };
        }
        catch (Exception ex) when (ex is not OutOfMemoryException)
        {
            _log.Write(LogLevel.Error, $"editor: {method} failed ({ex.GetType().Name})");
            response = new JsonObject { ["id"] = id, ["error"] = new JsonObject { ["code"] = BridgeError.Storage, ["detail"] = ex.GetType().Name } };
        }
        Post(response);
    }

    private async Task<JsonObject> DispatchAsync(string method, Params p)
    {
        switch (method)
        {
            case "app.info":
                p.Only();
                return new JsonObject { ["platform"] = _info.Platform, ["appVersion"] = _info.AppVersion, ["language"] = _info.Language };
            case "devices.list":
                // Not with app.info: the editor drops events until it has that answer.
                if (_smartHomeWanted)
                {
                    _smartHomeWanted = false;
                    OpenSmartHome();
                }
                if (_presetsWanted)
                {
                    _presetsWanted = false;
                    OpenPresets();
                }
            {
                p.Only();
                var devices = await _sync.ListDevicesAsync().ConfigureAwait(false);
                var selected = _selected;
                if (selected is not null && devices.All(d => d.DeviceId != selected)) selected = null;
                return new JsonObject { ["devices"] = DevicesJson(devices, IsLight), ["selected"] = selected };
            }
            case "tiles.get" when _tiles is not null:
            {
                p.Only("deviceId");
                var deviceId = p.DeviceId();
                _watched = deviceId;
                return new JsonObject { ["tiles"] = TilesJson(_tiles.For(deviceId)) };
            }
            case "device.rename":
                p.Only("deviceId", "name");
                await _sync.RenameAsync(p.DeviceId(), p.String("name")).ConfigureAwait(false);
                return new JsonObject();
            case "device.forget":
            {
                p.Only("deviceId");
                var deviceId = p.DeviceId();
                await _sync.ForgetAsync(deviceId).ConfigureAwait(false);
                _actions?.ForgetDevice(deviceId);
                return new JsonObject();
            }
            case "layout.get":
            {
                p.Only("deviceId");
                var (layout, sync) = await _sync.GetLayoutAsync(p.DeviceId()).ConfigureAwait(false);
                return new JsonObject { ["layout"] = layout?.ToJson(), ["sync"] = SyncJson(sync) };
            }
            case "layout.save":
            {
                p.Only("deviceId", "layout");
                var deviceId = p.DeviceId();
                var stored = await _sync.SaveLayoutAsync(deviceId, p.Object("layout")).ConfigureAwait(false);
                return new JsonObject { ["layout"] = stored.ToJson() };
            }
            case "layout.send":
                p.Only("deviceId");
                await _sync.SendLayoutAsync(p.DeviceId()).ConfigureAwait(false);
                return new JsonObject();
            case "layout.resolve":
            {
                p.Only("deviceId", "keep");
                var deviceId = p.DeviceId();
                var keep = p.String("keep") switch
                {
                    "computer" => true,
                    "deck" => false,
                    _ => throw new BridgeException(BridgeError.BadRequest, "keep is not computer or deck"),
                };
                await _sync.ResolveAsync(deviceId, keep).ConfigureAwait(false);
                return new JsonObject();
            }
            case "icon.put":
            {
                p.Only("data");
                var text = p.String("data");
                var buffer = new byte[IconFile.MaxBytes];
                if (!Convert.TryFromBase64String(text, buffer, out var length))
                    throw new BridgeException(BridgeError.InvalidIcon, "not base64 or too large");
                var iconId = await _sync.PutIconAsync(buffer[..length]).ConfigureAwait(false);
                return new JsonObject { ["iconId"] = iconId };
            }
            case "icon.get":
            {
                p.Only("iconId");
                var iconId = p.String("iconId");
                if (!IconFile.IsUploadedId(iconId)) throw new BridgeException(BridgeError.BadRequest, "malformed iconId");
                var data = await _sync.GetIconAsync(iconId).ConfigureAwait(false);
                return new JsonObject { ["data"] = Convert.ToBase64String(data) };
            }
            case "actions.get":
            {
                p.Only("deviceId");
                var deviceId = p.DeviceId();
                var cfg = _actions?.GetConfig(deviceId) ?? new HostActionsConfig();
                var hashes = _actions?.ApprovedHashes ?? [];
                return new JsonObject
                {
                    ["config"] = cfg.ToJson(),
                    ["approvedHashes"] = new JsonArray(hashes.Select(h => (JsonNode)JsonValue.Create(h)!).ToArray()),
                };
            }
            case "actions.save":
            {
                p.Only("deviceId", "config");
                var deviceId = p.DeviceId();
                var cfg = HostActionsConfig.FromJson(p.Object("config"));
                var stored = _actions is not null ? _actions.SaveConfig(deviceId, cfg) : cfg;
                var hashes = _actions?.ApprovedHashes ?? [];
                return new JsonObject
                {
                    ["config"] = stored.ToJson(),
                    ["approvedHashes"] = new JsonArray(hashes.Select(h => (JsonNode)JsonValue.Create(h)!).ToArray()),
                };
            }
            case "actions.approve":
            {
                p.Allowed(["command"], ["workingDir"]);
                var command = p.String("command");
                if (string.IsNullOrWhiteSpace(command) || System.Text.Encoding.UTF8.GetByteCount(command) > HostStep.MaxCommandBytes)
                    throw new BridgeException(BridgeError.BadRequest, "bad command");
                var wd = p.OptionalString("workingDir");
                if (System.Text.Encoding.UTF8.GetByteCount(wd) > HostStep.MaxFieldBytes)
                    throw new BridgeException(BridgeError.BadRequest, "workingDir too long");
                var hash = _actions is not null ? _actions.ApproveCommand(command, wd) : CommandAllowlist.ComputeHash(command, wd);
                var hashes = _actions?.ApprovedHashes ?? [hash];
                return new JsonObject
                {
                    ["hash"] = hash,
                    ["approvedHashes"] = new JsonArray(hashes.Select(h => (JsonNode)JsonValue.Create(h)!).ToArray()),
                };
            }
            case "actions.revoke":
            {
                p.Only("hash");
                var hash = p.String("hash");
                if (!CommandAllowlist.IsValidHash(hash)) throw new BridgeException(BridgeError.BadRequest, "bad hash");
                _actions?.RevokeHash(hash);
                var hashes = _actions?.ApprovedHashes ?? [];
                return new JsonObject
                {
                    ["approvedHashes"] = new JsonArray(hashes.Select(h => (JsonNode)JsonValue.Create(h)!).ToArray()),
                };
            }
            case "actions.test":
            {
                p.Only("deviceId", "pageId", "keyId");
                var deviceId = p.DeviceId();
                var pageId = p.String("pageId");
                var keyId = p.String("keyId");
                if (!HostActionsConfig.IsValidId(pageId) || !HostActionsConfig.IsValidId(keyId))
                    throw new BridgeException(BridgeError.BadRequest, "bad pageId or keyId");
                var res = _actions is not null
                    ? await _actions.RunBindingAsync(deviceId, pageId, keyId).ConfigureAwait(false)
                    : new ActionRunResult(false, "not_configured");
                var obj = new JsonObject { ["ok"] = res.Ok };
                if (res.ErrorCode is not null) obj["error"] = res.ErrorCode;
                return obj;
            }
            case "apps.list":
            {
                p.Only();
                var apps = _listApps();
                return new JsonObject { ["apps"] = new JsonArray(apps.Select(a => (JsonNode)a.ToJson()).ToArray()) };
            }
            case "apps.approval":
            case "apps.approve":
            case "apps.revoke":
            {
                p.Only("app");
                var app = p.String("app");
                if (System.Text.Encoding.UTF8.GetByteCount(app) > HostStep.MaxFieldBytes)
                    throw new BridgeException(BridgeError.BadRequest, "bad app");
                if (method != "apps.approval") _actions?.SetAppApproved(app, method == "apps.approve");
                var (needed, approved) = _actions?.AppApproval(app) ?? (false, false);
                return new JsonObject { ["needed"] = needed, ["approved"] = approved };
            }
            case "plugins.list":
                p.Only();
                return new JsonObject { ["plugins"] = _plugins?.Manifests() ?? [], ["connected"] = _plugins?.Connected ?? false, ["problem"] = _plugins?.HostProblem?.Invoke() };
            case "plugins.getSettings":
                p.Only("pluginId");
                return new JsonObject { ["settings"] = _plugins?.EditorSettings(p.PluginId()) ?? new JsonObject() };
            case "plugins.saveSettings":
                p.Only("pluginId", "settings");
            {
                var pluginId = p.PluginId();
                var changes = p.Object("settings");
                return new JsonObject { ["settings"] = _plugins?.SaveEditorSettings(pluginId, changes) ?? (JsonObject)changes.DeepClone() };
            }
            default:
                throw new BridgeException(BridgeError.UnknownMethod, method);
        }
    }

    // ---- asked for by the app ----

    private volatile bool _smartHomeWanted;
    private volatile bool _presetsWanted;

    /// <summary>The user chose "Smart home" in the app: its window opens in the editor, once the page is there.</summary>
    public void OpenSmartHome()
    {
        if (_infoAnswered) SendEvent("home.open", []);
        else _smartHomeWanted = true;
    }

    /// <summary>The setup guide offers ready-made pages: their dialog opens in the editor, once the page is there.</summary>
    public void OpenPresets()
    {
        if (_infoAnswered) SendEvent("presets.open", []);
        else _presetsWanted = true;
    }

    // ---- live values ----

    /// <summary>Several changes in a row become one event, for the deck in the preview only.</summary>
    private void OnTilesChanged(string deviceId)
    {
        if (!_infoAnswered || deviceId != _watched || Interlocked.Exchange(ref _tilesDue, 1) == 1) return;
        _ = Task.Run(async () =>
        {
            await Task.Delay(100).ConfigureAwait(false);
            Interlocked.Exchange(ref _tilesDue, 0);
            if (_watched is { } watched && _tiles is not null)
                SendEvent("tiles.changed", new JsonObject { ["deviceId"] = watched, ["tiles"] = TilesJson(_tiles.For(watched)) });
        });
    }

    private static JsonArray TilesJson(IEnumerable<TileUpdate> tiles) => new(tiles.Select(tile =>
    {
        var json = new JsonObject { ["pageId"] = tile.PageId, ["keyId"] = tile.KeyId };
        if (tile.HasLabel) json["label"] = tile.Label;
        if (tile.HasValueText) json["valueText"] = tile.ValueText;
        if (tile.HasProgress) json["progress"] = tile.Progress;
        if (tile.HasBgColor) json["bgColor"] = tile.BgColor;
        if (tile.HasIconId) json["iconId"] = tile.IconId;
        if (tile.HasToggleState) json["on"] = tile.ToggleState;
        return (JsonNode)json;
    }).ToArray());

    // ---- events ----

    private void OnDevicesChanged()
    {
        if (!_infoAnswered) return;
        _ = PostDevicesAsync();
    }

    private async Task PostDevicesAsync()
    {
        try
        {
            var devices = await _sync.ListDevicesAsync().ConfigureAwait(false);
            SendEvent("devices.changed", new JsonObject { ["devices"] = DevicesJson(devices, IsLight) });
        }
        catch (BridgeException)
        {
            // Shutting down.
        }
    }

    private void OnSyncChanged(string deviceId, SyncInfo sync) =>
        SendEvent("sync.changed", new JsonObject { ["deviceId"] = deviceId, ["sync"] = SyncJson(sync) });

    private void OnLayoutChanged(string deviceId, LayoutDocument layout) =>
        SendEvent("layout.changed", new JsonObject { ["deviceId"] = deviceId, ["layout"] = layout.ToJson() });

    private void SendEvent(string name, JsonObject parameters)
    {
        if (!_infoAnswered) return;
        Post(new JsonObject { ["event"] = name, ["params"] = parameters });
    }

    private void Post(JsonNode message)
    {
        try
        {
            _post(message.ToJsonString());
        }
        catch (Exception ex) when (ex is not OutOfMemoryException)
        {
            _log.Write(LogLevel.Warning, $"editor: cannot post to the page ({ex.GetType().Name})");
        }
    }

    // ---- JSON shapes ----

    private bool IsLight(string deviceId) => _display?.IsLight(deviceId) ?? false;

    public static JsonArray DevicesJson(IEnumerable<DeviceInfo> devices, Func<string, bool>? isLight = null) =>
        new(devices.Select(d => (JsonNode)DeviceJson(d, isLight?.Invoke(d.DeviceId) ?? false)).ToArray());

    public static JsonObject DeviceJson(DeviceInfo device, bool light = false)
    {
        var hello = device.Hello ?? new Hello();
        var caps = hello.Capabilities ?? new Capabilities();
        return new JsonObject
        {
            ["deviceId"] = device.DeviceId,
            ["name"] = device.Name,
            ["boardId"] = hello.BoardId,
            ["width"] = hello.Width,
            ["height"] = hello.Height,
            ["shape"] = hello.Shape == ScreenShape.Round ? "round" : "rect",
            ["usbHid"] = caps.UsbHid,
            ["ble"] = caps.Ble,
            ["wifi"] = caps.Wifi,
            ["connected"] = device.Connected,
            ["link"] = device.Link switch
            {
                LinkKind.Usb => "usb",
                LinkKind.Bluetooth => "bluetooth",
                LinkKind.Wifi => "wifi",
                _ => null,
            },
            ["firmwareVersion"] = hello.FirmwareVersion,
            ["firmwareMismatch"] = device.FirmwareMismatch,
            // The deck shows light colours, so the preview does too (D-058).
            ["light"] = light,
            ["sync"] = SyncJson(device.Sync),
        };
    }

    public static JsonObject SyncJson(SyncInfo sync) => new()
    {
        ["state"] = sync.State switch
        {
            SyncState.None => "none",
            SyncState.Draft => "draft",
            SyncState.Pending => "pending",
            SyncState.Sending => "sending",
            SyncState.Pulling => "pulling",
            SyncState.Synced => "synced",
            SyncState.Conflict => "conflict",
            _ => "failed",
        },
        ["progress"] = sync.Progress is { } progress ? (JsonNode)Math.Round(progress, 4) : null,
        ["error"] = sync.Error switch
        {
            SyncError.Link => "link",
            SyncError.Rejected => "rejected",
            SyncError.StorageFull => "storage_full",
            SyncError.Timeout => "timeout",
            _ => null,
        },
    };

    /// <summary>Strict reading of a request's params.</summary>
    private sealed class Params(JsonObject values)
    {
        /// <summary>Exactly these names (all required).</summary>
        public void Only(params string[] names)
        {
            if (values.Count != names.Length || names.Any(n => !values.ContainsKey(n)))
                throw new BridgeException(BridgeError.BadRequest, $"params must be exactly: {string.Join(", ", names)}");
        }

        public void Allowed(string[] required, string[] optional)
        {
            var all = required.Concat(optional).ToHashSet(StringComparer.Ordinal);
            if (required.Any(r => !values.ContainsKey(r)) || values.Any(kv => !all.Contains(kv.Key)))
                throw new BridgeException(BridgeError.BadRequest, "unexpected or missing params");
        }

        public string OptionalString(string name)
        {
            if (!values.TryGetPropertyValue(name, out var node) || node is null) return "";
            if (node is JsonValue v && v.GetValueKind() == JsonValueKind.String && v.TryGetValue<string>(out var s)) return s ?? "";
            throw new BridgeException(BridgeError.BadRequest, $"{name} is not a string");
        }

        public string String(string name) =>
            values[name] is JsonValue v && v.GetValueKind() == JsonValueKind.String && v.TryGetValue<string>(out var s)
                ? s
                : throw new BridgeException(BridgeError.BadRequest, $"{name} is not a string");

        public JsonObject Object(string name) =>
            values[name] as JsonObject ?? throw new BridgeException(BridgeError.BadRequest, $"{name} is not an object");

        public string PluginId()
        {
            var id = String("pluginId");
            return PluginHub.IsValidPluginId(id) ? id : throw new BridgeException(BridgeError.BadRequest, "bad pluginId");
        }

        public string DeviceId()
        {
            var id = String("deviceId");
            return SessionCore.IsWellFormedDeviceId(id) ? id : throw new BridgeException(BridgeError.BadRequest, "malformed deviceId");
        }
    }
}
