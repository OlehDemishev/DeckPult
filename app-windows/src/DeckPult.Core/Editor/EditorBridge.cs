using System.Text.Json;
using System.Text.Json.Nodes;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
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
    private readonly AppInfo _info;
    private readonly Action<string> _post;
    private readonly ILinkLog _log;
    private volatile bool _infoAnswered;
    private volatile string? _selected;

    public EditorBridge(LayoutSync sync, AppInfo info, Action<string> post, ILinkLog log)
    {
        _sync = sync;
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
    }

    /// <summary>The page is (re)loading: no events until it asked for <c>app.info</c> again.</summary>
    public void Reset() => _infoAnswered = false;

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
            if (ex.Code is not (BridgeError.NotFound or BridgeError.NotConnected or BridgeError.Busy))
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
            {
                p.Only();
                var devices = await _sync.ListDevicesAsync().ConfigureAwait(false);
                var selected = _selected;
                if (selected is not null && devices.All(d => d.DeviceId != selected)) selected = null;
                return new JsonObject { ["devices"] = DevicesJson(devices), ["selected"] = selected };
            }
            case "device.rename":
                p.Only("deviceId", "name");
                await _sync.RenameAsync(p.DeviceId(), p.String("name")).ConfigureAwait(false);
                return new JsonObject();
            case "device.forget":
                p.Only("deviceId");
                await _sync.ForgetAsync(p.DeviceId()).ConfigureAwait(false);
                return new JsonObject();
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
            default:
                throw new BridgeException(BridgeError.UnknownMethod, method);
        }
    }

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
            SendEvent("devices.changed", new JsonObject { ["devices"] = DevicesJson(devices) });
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

    public static JsonArray DevicesJson(IEnumerable<DeviceInfo> devices) => new(devices.Select(d => (JsonNode)DeviceJson(d)).ToArray());

    public static JsonObject DeviceJson(DeviceInfo device)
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

        public string String(string name) =>
            values[name] is JsonValue v && v.GetValueKind() == JsonValueKind.String && v.TryGetValue<string>(out var s)
                ? s
                : throw new BridgeException(BridgeError.BadRequest, $"{name} is not a string");

        public JsonObject Object(string name) =>
            values[name] as JsonObject ?? throw new BridgeException(BridgeError.BadRequest, $"{name} is not an object");

        public string DeviceId()
        {
            var id = String("deviceId");
            return SessionCore.IsWellFormedDeviceId(id) ? id : throw new BridgeException(BridgeError.BadRequest, "malformed deviceId");
        }
    }
}
