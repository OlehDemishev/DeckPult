using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Core.Plugins;
using DeckPult.Protocol;

namespace DeckPult.Core.Actions;

public sealed record InstalledAppInfo(string Name, string BundleId, string Path)
{
    public JsonObject ToJson() => new()
    {
        ["name"] = Name,
        ["bundleId"] = BundleId,
        ["path"] = Path,
    };
}

public sealed record HostStep(string Type, string App = "", string Url = "", string Command = "", string WorkingDir = "",
    string PageId = "", uint Ms = 0)
{
    public const uint MaxDelayMs = 30_000;
    public const int MaxCommandBytes = 4096;
    public const int MaxFieldBytes = 1024;

    public static bool IsSafeUrl(string? raw)
    {
        var trimmed = raw?.Trim() ?? "";
        if (trimmed.Length == 0 || !Uri.TryCreate(trimmed, UriKind.Absolute, out var uri)) return false;
        var scheme = uri.Scheme.ToLowerInvariant();
        if (scheme is "file" or "javascript" or "data" or "vbscript") return false;
        if (scheme is "http" or "https") return !string.IsNullOrEmpty(uri.Host);
        return !string.IsNullOrEmpty(scheme);
    }

    public JsonObject ToJson() => Type switch
    {
        "openApp" => new JsonObject { ["type"] = "openApp", ["app"] = App },
        "openUrl" => new JsonObject { ["type"] = "openUrl", ["url"] = Url },
        "shell" => WorkingDir.Length > 0
            ? new JsonObject { ["type"] = "shell", ["command"] = Command, ["workingDir"] = WorkingDir }
            : new JsonObject { ["type"] = "shell", ["command"] = Command },
        "switchPage" => new JsonObject { ["type"] = "switchPage", ["pageId"] = PageId },
        "delay" => new JsonObject { ["type"] = "delay", ["ms"] = Ms },
        _ => throw new InvalidOperationException($"Unknown step type: {Type}"),
    };

    public static HostStep FromJson(JsonObject obj)
    {
        var type = obj["type"] is JsonValue tv && tv.TryGetValue<string>(out var t) ? t : null;
        return type switch
        {
            "openApp" => ParseOpenApp(obj),
            "openUrl" => ParseOpenUrl(obj),
            "shell" => ParseShell(obj),
            "switchPage" => ParseSwitchPage(obj),
            "delay" => ParseDelay(obj),
            _ => throw new BridgeException(BridgeError.BadRequest, "unknown step type"),
        };
    }

    private static HostStep ParseOpenApp(JsonObject obj)
    {
        var app = ReadString(obj, "app");
        if (string.IsNullOrWhiteSpace(app) || Encoding.UTF8.GetByteCount(app) > MaxFieldBytes)
            throw new BridgeException(BridgeError.BadRequest, "bad app");
        return new HostStep("openApp", App: app);
    }

    private static HostStep ParseOpenUrl(JsonObject obj)
    {
        var url = ReadString(obj, "url");
        if (!IsSafeUrl(url) || Encoding.UTF8.GetByteCount(url) > MaxFieldBytes)
            throw new BridgeException(BridgeError.BadRequest, "bad url");
        return new HostStep("openUrl", Url: url);
    }

    private static HostStep ParseShell(JsonObject obj)
    {
        var cmd = ReadString(obj, "command");
        if (string.IsNullOrWhiteSpace(cmd) || Encoding.UTF8.GetByteCount(cmd) > MaxCommandBytes)
            throw new BridgeException(BridgeError.BadRequest, "bad command");
        var wd = ReadOptionalString(obj, "workingDir");
        if (Encoding.UTF8.GetByteCount(wd) > MaxFieldBytes)
            throw new BridgeException(BridgeError.BadRequest, "workingDir too long");
        return new HostStep("shell", Command: cmd, WorkingDir: wd);
    }

    private static HostStep ParseSwitchPage(JsonObject obj)
    {
        var pageId = ReadString(obj, "pageId");
        if (!HostActionsConfig.IsValidId(pageId))
            throw new BridgeException(BridgeError.BadRequest, "bad pageId");
        return new HostStep("switchPage", PageId: pageId);
    }

    private static HostStep ParseDelay(JsonObject obj)
    {
        if (obj["ms"] is not JsonValue mv || mv.GetValueKind() != JsonValueKind.Number
            || !mv.TryGetValue<long>(out var ms) || ms < 10 || ms > MaxDelayMs)
            throw new BridgeException(BridgeError.BadRequest, "bad delay ms");
        return new HostStep("delay", Ms: (uint)ms);
    }

    internal static string ReadString(JsonObject obj, string key) =>
        obj[key] is JsonValue v && v.GetValueKind() == JsonValueKind.String && v.TryGetValue<string>(out var s)
            ? s
            : throw new BridgeException(BridgeError.BadRequest, $"{key} is not a string");

    internal static string ReadOptionalString(JsonObject obj, string key)
    {
        var node = obj[key];
        if (node is null) return "";
        if (node is JsonValue v && v.GetValueKind() == JsonValueKind.String && v.TryGetValue<string>(out var s)) return s;
        throw new BridgeException(BridgeError.BadRequest, $"{key} is not a string");
    }
}

public sealed record HostAction(
    string Kind,
    string App = "",
    string Url = "",
    string Command = "",
    string WorkingDir = "",
    string PageId = "",
    string SwitchPageId = "",
    IReadOnlyList<HostStep>? Steps = null,
    IReadOnlyList<HostStep>? OnSteps = null,
    IReadOnlyList<HostStep>? OffSteps = null,
    string Source = "",
    uint IntervalSec = 5,
    string Mode = "",
    string CwCommand = "",
    string CcwCommand = "",
    string PressCommand = "",
    string PluginId = "",
    string ActionId = "",
    JsonObject? PluginParams = null)
{
    public const int MaxSteps = 20;
    private static readonly HashSet<string> WidgetSources = ["clock", "cpu", "memory", "volume", "shell"];
    private static readonly HashSet<string> EncoderModes = ["volume", "shell"];

    public JsonObject ToJson()
    {
        var obj = new JsonObject { ["kind"] = Kind };
        switch (Kind)
        {
            case "openApp":
                obj["app"] = App;
                if (SwitchPageId.Length > 0) obj["switchPageId"] = SwitchPageId;
                break;
            case "openUrl":
                obj["url"] = Url;
                if (SwitchPageId.Length > 0) obj["switchPageId"] = SwitchPageId;
                break;
            case "shell":
                obj["command"] = Command;
                if (WorkingDir.Length > 0) obj["workingDir"] = WorkingDir;
                if (SwitchPageId.Length > 0) obj["switchPageId"] = SwitchPageId;
                break;
            case "switchPage":
                obj["pageId"] = PageId;
                break;
            case "multi":
                obj["steps"] = new JsonArray((Steps ?? []).Select(s => (JsonNode)s.ToJson()).ToArray());
                break;
            case "toggle":
                obj["onSteps"] = new JsonArray((OnSteps ?? []).Select(s => (JsonNode)s.ToJson()).ToArray());
                obj["offSteps"] = new JsonArray((OffSteps ?? []).Select(s => (JsonNode)s.ToJson()).ToArray());
                break;
            case "widget":
                obj["source"] = Source;
                obj["intervalSec"] = IntervalSec;
                if (Command.Length > 0) obj["command"] = Command;
                if (WorkingDir.Length > 0) obj["workingDir"] = WorkingDir;
                break;
            case "encoder":
                obj["mode"] = Mode;
                if (CwCommand.Length > 0) obj["cwCommand"] = CwCommand;
                if (CcwCommand.Length > 0) obj["ccwCommand"] = CcwCommand;
                if (PressCommand.Length > 0) obj["pressCommand"] = PressCommand;
                if (WorkingDir.Length > 0) obj["workingDir"] = WorkingDir;
                break;
            case "plugin":
                obj["pluginId"] = PluginId;
                obj["actionId"] = ActionId;
                obj["params"] = PluginParams?.DeepClone() as JsonObject ?? new JsonObject();
                break;
        }
        return obj;
    }

    public static HostAction FromJson(JsonObject obj)
    {
        var kind = HostStep.ReadString(obj, "kind");
        string OptionalSwitchPage()
        {
            var pid = HostStep.ReadOptionalString(obj, "switchPageId");
            if (pid.Length > 0 && !HostActionsConfig.IsValidId(pid))
                throw new BridgeException(BridgeError.BadRequest, "bad switchPageId");
            return pid;
        }

        List<HostStep> ParseSteps(string key)
        {
            if (obj[key] is null) return [];
            if (obj[key] is not JsonArray arr || arr.Count > MaxSteps)
                throw new BridgeException(BridgeError.BadRequest, $"bad {key}");
            var list = new List<HostStep>(arr.Count);
            foreach (var item in arr)
            {
                if (item is not JsonObject stepObj) throw new BridgeException(BridgeError.BadRequest, "step is not an object");
                list.Add(HostStep.FromJson(stepObj));
            }
            return list;
        }

        switch (kind)
        {
            case "openApp":
            {
                var app = HostStep.ReadString(obj, "app");
                if (string.IsNullOrWhiteSpace(app) || Encoding.UTF8.GetByteCount(app) > HostStep.MaxFieldBytes)
                    throw new BridgeException(BridgeError.BadRequest, "bad app");
                return new HostAction("openApp", App: app, SwitchPageId: OptionalSwitchPage());
            }
            case "openUrl":
            {
                var url = HostStep.ReadString(obj, "url");
                if (!HostStep.IsSafeUrl(url) || Encoding.UTF8.GetByteCount(url) > HostStep.MaxFieldBytes)
                    throw new BridgeException(BridgeError.BadRequest, "bad url");
                return new HostAction("openUrl", Url: url, SwitchPageId: OptionalSwitchPage());
            }
            case "shell":
            {
                var cmd = HostStep.ReadString(obj, "command");
                if (string.IsNullOrWhiteSpace(cmd) || Encoding.UTF8.GetByteCount(cmd) > HostStep.MaxCommandBytes)
                    throw new BridgeException(BridgeError.BadRequest, "bad command");
                var wd = HostStep.ReadOptionalString(obj, "workingDir");
                if (Encoding.UTF8.GetByteCount(wd) > HostStep.MaxFieldBytes)
                    throw new BridgeException(BridgeError.BadRequest, "workingDir too long");
                return new HostAction("shell", Command: cmd, WorkingDir: wd, SwitchPageId: OptionalSwitchPage());
            }
            case "switchPage":
            {
                var pid = HostStep.ReadString(obj, "pageId");
                if (!HostActionsConfig.IsValidId(pid))
                    throw new BridgeException(BridgeError.BadRequest, "bad pageId");
                return new HostAction("switchPage", PageId: pid);
            }
            case "multi":
            {
                if (obj["steps"] is not JsonArray)
                    throw new BridgeException(BridgeError.BadRequest, "bad steps");
                return new HostAction("multi", Steps: ParseSteps("steps"));
            }
            case "toggle":
                return new HostAction("toggle", OnSteps: ParseSteps("onSteps"), OffSteps: ParseSteps("offSteps"));
            case "widget":
            {
                var source = HostStep.ReadString(obj, "source");
                if (!WidgetSources.Contains(source)) throw new BridgeException(BridgeError.BadRequest, "bad widget source");
                uint interval = 5;
                if (obj["intervalSec"] is JsonValue iv && iv.TryGetValue<long>(out var sec))
                    interval = (uint)Math.Clamp(sec, 1, 3600);
                var cmd = HostStep.ReadOptionalString(obj, "command");
                var wd = HostStep.ReadOptionalString(obj, "workingDir");
                return new HostAction("widget", Source: source, IntervalSec: interval, Command: cmd, WorkingDir: wd);
            }
            case "encoder":
            {
                var mode = HostStep.ReadString(obj, "mode");
                if (!EncoderModes.Contains(mode)) throw new BridgeException(BridgeError.BadRequest, "bad encoder mode");
                return new HostAction(
                    "encoder",
                    Mode: mode,
                    CwCommand: HostStep.ReadOptionalString(obj, "cwCommand"),
                    CcwCommand: HostStep.ReadOptionalString(obj, "ccwCommand"),
                    PressCommand: HostStep.ReadOptionalString(obj, "pressCommand"),
                    WorkingDir: HostStep.ReadOptionalString(obj, "workingDir"));
            }
            case "plugin":
            {
                var pluginId = HostStep.ReadString(obj, "pluginId");
                var actionId = HostStep.ReadString(obj, "actionId");
                if (string.IsNullOrWhiteSpace(pluginId) || string.IsNullOrWhiteSpace(actionId))
                    throw new BridgeException(BridgeError.BadRequest, "bad plugin action");
                var pObj = obj["params"] as JsonObject ?? new JsonObject();
                return new HostAction("plugin", PluginId: pluginId, ActionId: actionId, PluginParams: (JsonObject)pObj.DeepClone());
            }
            default:
                throw new BridgeException(BridgeError.BadRequest, "unknown host action kind");
        }
    }
}

public sealed record AppRule(string Id, string App, string PageId, string AppName = "", bool Enabled = true)
{
    public bool Matches(string? bundleOrExe, string? appName)
    {
        if (!Enabled) return false;
        var target = App.Trim();
        if (target.Length == 0) return false;
        if (!string.IsNullOrEmpty(bundleOrExe) && string.Equals(bundleOrExe, target, StringComparison.OrdinalIgnoreCase)) return true;
        if (!string.IsNullOrEmpty(appName) && string.Equals(appName, target, StringComparison.OrdinalIgnoreCase)) return true;
        var display = AppName.Trim();
        if (display.Length > 0 && !string.IsNullOrEmpty(appName) && string.Equals(appName, display, StringComparison.OrdinalIgnoreCase)) return true;
        return false;
    }

    public JsonObject ToJson()
    {
        var obj = new JsonObject
        {
            ["id"] = Id,
            ["app"] = App,
            ["pageId"] = PageId,
            ["enabled"] = Enabled,
        };
        if (AppName.Length > 0) obj["appName"] = AppName;
        return obj;
    }

    public static AppRule FromJson(JsonObject obj)
    {
        var id = HostStep.ReadString(obj, "id");
        if (id.Length == 0 || Encoding.UTF8.GetByteCount(id) > 64)
            throw new BridgeException(BridgeError.BadRequest, "bad app rule id");
        var app = HostStep.ReadString(obj, "app");
        if (string.IsNullOrWhiteSpace(app) || Encoding.UTF8.GetByteCount(app) > 256)
            throw new BridgeException(BridgeError.BadRequest, "bad app rule app");
        var pageId = HostStep.ReadString(obj, "pageId");
        if (!HostActionsConfig.IsValidId(pageId))
            throw new BridgeException(BridgeError.BadRequest, "bad app rule pageId");
        var appName = HostStep.ReadOptionalString(obj, "appName");
        var enabled = obj["enabled"] is JsonValue ev && ev.TryGetValue<bool>(out var b) ? b : true;
        return new AppRule(id, app, pageId, appName, enabled);
    }
}

public sealed class HostActionsConfig
{
    public const int Format = 1;
    public const int MaxBindings = 512;
    public const int MaxRules = 64;

    public Dictionary<string, HostAction> Bindings { get; }
    public List<AppRule> AppRules { get; }
    public bool AutoSwitchEnabled { get; }

    public HostActionsConfig(Dictionary<string, HostAction>? bindings = null, List<AppRule>? appRules = null,
        bool autoSwitchEnabled = true)
    {
        Bindings = bindings ?? new(StringComparer.Ordinal);
        AppRules = appRules ?? new();
        AutoSwitchEnabled = autoSwitchEnabled;
    }

    public static string BindingKey(string pageId, string keyId) => $"{pageId}/{keyId}";

    public static bool IsValidBindingKey(string key)
    {
        var parts = key.Split('/');
        return parts.Length == 2 && IsValidId(parts[0]) && IsValidId(parts[1]);
    }

    public static bool IsValidId(string? id)
    {
        if (string.IsNullOrEmpty(id)) return false;
        var bytes = Encoding.UTF8.GetBytes(id);
        if (bytes.Length is < 1 or > 23) return false;
        foreach (var b in bytes)
        {
            var ok = (b >= '0' && b <= '9') || (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || b == '_' || b == '-';
            if (!ok) return false;
        }
        return true;
    }

    public JsonObject ToJson()
    {
        var bObj = new JsonObject();
        foreach (var (k, v) in Bindings) bObj[k] = v.ToJson();
        return new JsonObject
        {
            ["format"] = Format,
            ["bindings"] = bObj,
            ["appRules"] = new JsonArray(AppRules.Select(r => (JsonNode)r.ToJson()).ToArray()),
            ["autoSwitchEnabled"] = AutoSwitchEnabled,
        };
    }

    public static HostActionsConfig FromJson(JsonObject obj)
    {
        foreach (var kv in obj)
        {
            if (kv.Key is not ("format" or "bindings" or "appRules" or "autoSwitchEnabled"))
                throw new BridgeException(BridgeError.BadRequest, $"unknown key {kv.Key}");
        }
        if (obj["format"] is JsonValue fv && (!fv.TryGetValue<int>(out var fmt) || fmt != Format))
            throw new BridgeException(BridgeError.BadRequest, "unknown host actions format");

        var bindings = new Dictionary<string, HostAction>(StringComparer.Ordinal);
        if (obj["bindings"] is not null)
        {
            if (obj["bindings"] is not JsonObject map || map.Count > MaxBindings)
                throw new BridgeException(BridgeError.BadRequest, "bad bindings");
            foreach (var (k, v) in map)
            {
                if (!IsValidBindingKey(k) || v is not JsonObject actionObj)
                    throw new BridgeException(BridgeError.BadRequest, "bad binding");
                bindings[k] = HostAction.FromJson(actionObj);
            }
        }
        var rules = new List<AppRule>();
        if (obj["appRules"] is not null)
        {
            if (obj["appRules"] is not JsonArray arr || arr.Count > MaxRules)
                throw new BridgeException(BridgeError.BadRequest, "bad appRules");
            foreach (var item in arr)
            {
                if (item is not JsonObject rObj) throw new BridgeException(BridgeError.BadRequest, "bad appRule");
                rules.Add(AppRule.FromJson(rObj));
            }
        }
        var autoSwitch = obj["autoSwitchEnabled"] is JsonValue av && av.TryGetValue<bool>(out var b) ? b : true;
        return new HostActionsConfig(bindings, rules, autoSwitch);
    }
}

/// <summary>SHA-256 allowlist for shell/script commands approved on this computer (D-034).</summary>
public sealed class CommandAllowlist
{
    private readonly HashSet<string> _hashes;

    public CommandAllowlist(IEnumerable<string>? hashes = null)
    {
        _hashes = new HashSet<string>(hashes ?? [], StringComparer.Ordinal);
    }

    public IReadOnlyList<string> Hashes => _hashes.OrderBy(h => h, StringComparer.Ordinal).ToList();

    public static string ComputeHash(string command, string workingDir = "")
    {
        var cmdBytes = Encoding.UTF8.GetBytes(command);
        var wdBytes = Encoding.UTF8.GetBytes(workingDir);
        var payload = new byte[cmdBytes.Length + 1 + wdBytes.Length];
        Buffer.BlockCopy(cmdBytes, 0, payload, 0, cmdBytes.Length);
        payload[cmdBytes.Length] = 0;
        Buffer.BlockCopy(wdBytes, 0, payload, cmdBytes.Length + 1, wdBytes.Length);
        return Convert.ToHexString(SHA256.HashData(payload)).ToLowerInvariant();
    }

    public static bool IsValidHash(string? hash) =>
        hash is { Length: 64 } && hash.All(c => (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));

    public bool IsApproved(string command, string workingDir = "") =>
        _hashes.Contains(ComputeHash(command, workingDir));

    public string Approve(string command, string workingDir = "")
    {
        var h = ComputeHash(command, workingDir);
        _hashes.Add(h);
        return h;
    }

    public void Revoke(string hash) => _hashes.Remove(hash);

    /// <summary>
    /// The hash that approves opening an application outside the usual folders (<see cref="AppLocator"/>). Never equal
    /// to a command's: what a command's hash covers always has a zero byte, this never does. Same as in the Mac app.
    /// </summary>
    public static string? ComputeAppHash(string? app)
    {
        app = app?.Trim() ?? "";
        if (app.Length == 0 || app.Contains('\0')) return null;
        return Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes($"deckpult-open-app\n{app}"))).ToLowerInvariant();
    }

    public bool IsAppApproved(string? app) => ComputeAppHash(app) is { } h && _hashes.Contains(h);

    public void SetAppApproved(string? app, bool approved)
    {
        if (ComputeAppHash(app) is not { } h) return;
        if (approved) _hashes.Add(h);
        else _hashes.Remove(h);
    }
}

public interface IHostActionExecutor
{
    /// <summary>Presses keys for a deck that is no keyboard.</summary>
    Task PressAsync(HidAction action) => throw new NotSupportedException("this computer cannot press keys");

    /// <summary>Whether opening this application needs the user's approval on this computer (<see cref="AppLocator"/>).</summary>
    bool AppNeedsApproval(string app);

    Task OpenAppAsync(string app, CancellationToken ct = default);
    Task OpenUrlAsync(Uri url, CancellationToken ct = default);
    Task RunShellAsync(string command, string? workingDir, CancellationToken ct = default);

    /// <summary>A widget's command: what it printed, limited in time and size.</summary>
    Task<string> RunShellOutputAsync(string command, string? workingDir, CancellationToken ct = default);

    /// <summary>The output volume; null without an output that has one.</summary>
    VolumeLevel? ReadVolume();

    /// <summary>Changes the volume by percent points and ends mute. Null without an output.</summary>
    VolumeLevel? ChangeVolume(int percentPoints);

    /// <summary>Null without an output.</summary>
    VolumeLevel? ToggleMute();

    /// <summary>The share in use, 0 to 1, of <c>cpu</c> or <c>memory</c>; null if unknown.</summary>
    double? ReadLoad(string source);

    /// <summary>The programs that announce music or video, and whether each plays; empty if none does or it is unknown.</summary>
    IReadOnlyDictionary<string, PlayerState> ReadPlayers();

    /// <summary>Locks the computer's screen.</summary>
    /// <exception cref="InvalidOperationException">Windows refused.</exception>
    void LockScreen();
}

public readonly record struct VolumeLevel(int Percent, bool Muted);

public sealed record ActionRunResult(bool Ok, string? ErrorCode = null);

public sealed class HostActionStore
{
    private readonly string _actionsDir;
    private readonly string _allowlistPath;

    public HostActionStore(string rootDir)
    {
        _actionsDir = Path.Combine(rootDir, "actions");
        _allowlistPath = Path.Combine(rootDir, "allowlist.json");
    }

    public Dictionary<string, HostActionsConfig> LoadAll()
    {
        var result = new Dictionary<string, HostActionsConfig>(StringComparer.Ordinal);
        if (!Directory.Exists(_actionsDir)) return result;
        foreach (var file in Directory.EnumerateFiles(_actionsDir, "*.json"))
        {
            var deviceId = Path.GetFileNameWithoutExtension(file);
            if (!SessionCore.IsWellFormedDeviceId(deviceId)) continue;
            try
            {
                if (JsonNode.Parse(File.ReadAllText(file)) is JsonObject obj)
                    result[deviceId] = HostActionsConfig.FromJson(obj);
            }
            catch
            {
                // Ignore corrupted file.
            }
        }
        return result;
    }

    public void Save(string deviceId, HostActionsConfig config)
    {
        if (!SessionCore.IsWellFormedDeviceId(deviceId))
            throw new BridgeException(BridgeError.BadRequest, "malformed deviceId");
        Directory.CreateDirectory(_actionsDir);
        AtomicWrite(Path.Combine(_actionsDir, $"{deviceId}.json"), config.ToJson().ToJsonString());
    }

    public void Delete(string deviceId)
    {
        if (!SessionCore.IsWellFormedDeviceId(deviceId)) return;
        var path = Path.Combine(_actionsDir, $"{deviceId}.json");
        if (File.Exists(path)) File.Delete(path);
    }

    public CommandAllowlist LoadAllowlist()
    {
        if (!File.Exists(_allowlistPath)) return new CommandAllowlist();
        try
        {
            if (JsonNode.Parse(File.ReadAllText(_allowlistPath)) is JsonObject obj && obj["hashes"] is JsonArray arr)
            {
                var hashes = arr.OfType<JsonValue>()
                    .Select(v => v.TryGetValue<string>(out var s) ? s : null)
                    .Where(CommandAllowlist.IsValidHash)
                    .Cast<string>();
                return new CommandAllowlist(hashes);
            }
        }
        catch { }
        return new CommandAllowlist();
    }

    public void SaveAllowlist(CommandAllowlist allowlist)
    {
        Directory.CreateDirectory(_actionsDir);
        var obj = new JsonObject
        {
            ["format"] = 1,
            ["hashes"] = new JsonArray(allowlist.Hashes.Select(h => (JsonNode)JsonValue.Create(h)!).ToArray()),
        };
        AtomicWrite(_allowlistPath, obj.ToJsonString());
    }

    private static void AtomicWrite(string path, string content)
    {
        var tmp = $"{path}.{Guid.NewGuid():N}.tmp";
        File.WriteAllText(tmp, content, Encoding.UTF8);
        File.Move(tmp, path, overwrite: true);
    }
}

/// <summary>A command this computer was told to run, and one key that runs it.</summary>
public sealed record ApprovedCommand(string Hash, string Command, string Place);

public sealed partial class ActionEngine : IDisposable
{
    private readonly HostActionStore _store;
    private readonly IDeckLinks _links;
    private readonly IHostActionExecutor _executor;
    private readonly Func<uint, Task> _delay;
    private readonly object _gate = new();
    private readonly Dictionary<string, HostActionsConfig> _configs;
    private readonly Dictionary<string, string> _lastAutoPage = new(StringComparer.Ordinal);
    private readonly Dictionary<string, bool> _toggleStates = new(StringComparer.Ordinal);
    private CommandAllowlist _allowlist;

    public ActionEngine(HostActionStore store, IDeckLinks links, IHostActionExecutor executor,
        Func<uint, Task>? delay = null, TimeProvider? time = null, PluginHub? plugins = null)
    {
        _plugins = plugins;
        _time = time ?? TimeProvider.System;
        _store = store;
        _links = links;
        _executor = executor;
        _delay = delay ?? (ms => Task.Delay((int)ms));
        _configs = store.LoadAll();
        _allowlist = store.LoadAllowlist();
        _links.MessageReceived += OnMessage;
        ConnectPlugins();
    }

    public void Dispose()
    {
        _links.MessageReceived -= OnMessage;
        DisconnectPlugins();
        _stopped.Cancel();
    }

    public HostActionsConfig GetConfig(string deviceId)
    {
        lock (_gate) return _configs.TryGetValue(deviceId, out var c) ? c : new HostActionsConfig();
    }

    public HostActionsConfig SaveConfig(string deviceId, HostActionsConfig config)
    {
        _store.Save(deviceId, config);
        HostActionsConfig before;
        lock (_gate)
        {
            before = _configs.TryGetValue(deviceId, out var c) ? c : new HostActionsConfig();
            _configs[deviceId] = config;
            _lastAutoPage.Remove(deviceId);
            ForgetWidgets(deviceId);
        }
        TellPluginTiles("willDisappear", deviceId, before, except: config);
        PluginTilesAppear(deviceId);
        if (_started) _ = PollWidgetsAsync(force: true);
        return config;
    }

    /// <summary>Whether this deck's pages follow the application in front (the rules stay either way).</summary>
    public void SetFollowsApps(string deviceId, bool follows)
    {
        var config = GetConfig(deviceId);
        if (config.AutoSwitchEnabled == follows) return;
        SaveConfig(deviceId, new HostActionsConfig(config.Bindings, config.AppRules, follows));
    }

    /// <summary>Switches one "page by app" rule on or off, or removes it (null).</summary>
    public void ChangeRule(string deviceId, string ruleId, bool? enabled)
    {
        var config = GetConfig(deviceId);
        var rules = config.AppRules
            .Where(r => enabled is not null || r.Id != ruleId)
            .Select(r => r.Id == ruleId && enabled is { } on ? r with { Enabled = on } : r).ToList();
        SaveConfig(deviceId, new HostActionsConfig(config.Bindings, rules, config.AutoSwitchEnabled));
    }

    /// <summary>
    /// The approved commands that a key on one of these decks runs. The allowlist keeps hashes only, so a command no
    /// key names any more cannot be shown, only counted.
    /// </summary>
    public (IReadOnlyList<ApprovedCommand> Shown, int Others) ApprovedCommands(IEnumerable<(string Id, string Name)> decks)
    {
        var hashes = ApprovedHashes.ToHashSet(StringComparer.Ordinal);
        var shown = new Dictionary<string, ApprovedCommand>(StringComparer.Ordinal);
        foreach (var (id, name) in decks)
        {
            foreach (var (key, action) in GetConfig(id).Bindings.OrderBy(b => b.Key, StringComparer.Ordinal))
            {
                if (action.Kind != "shell") continue;
                var hash = CommandAllowlist.ComputeHash(action.Command, action.WorkingDir);
                if (hashes.Contains(hash)) shown.TryAdd(hash, new ApprovedCommand(hash, action.Command, $"{name} · {key}"));
            }
        }
        return (shown.Values.OrderBy(c => c.Place, StringComparer.Ordinal).ToList(), hashes.Count(h => !shown.ContainsKey(h)));
    }

    public void ForgetDevice(string deviceId)
    {
        _store.Delete(deviceId);
        TellPluginTiles("willDisappear", deviceId, GetConfig(deviceId));
        lock (_gate)
        {
            _lastKnownPage.Remove(deviceId);
            _heldPages.Remove(deviceId);
            _configs.Remove(deviceId);
            _lastAutoPage.Remove(deviceId);
            ForgetWidgets(deviceId);
        }
    }

    public IReadOnlyList<string> ApprovedHashes
    {
        get { lock (_gate) return _allowlist.Hashes; }
    }

    public string ApproveCommand(string command, string workingDir = "")
    {
        lock (_gate)
        {
            var h = _allowlist.Approve(command, workingDir);
            _store.SaveAllowlist(_allowlist);
            return h;
        }
    }

    public void RevokeHash(string hash)
    {
        lock (_gate)
        {
            _allowlist.Revoke(hash);
            _store.SaveAllowlist(_allowlist);
        }
    }

    /// <summary>For the editor: whether an application needs approval to open, and has it.</summary>
    public (bool Needed, bool Approved) AppApproval(string app)
    {
        var needed = _executor.AppNeedsApproval(app);
        lock (_gate) return (needed, _allowlist.IsAppApproved(app));
    }

    public void SetAppApproved(string app, bool approved)
    {
        lock (_gate)
        {
            _allowlist.SetAppApproved(app, approved);
            _store.SaveAllowlist(_allowlist);
        }
    }

    /// <summary>Opens an application; one outside the usual folders only after approval.</summary>
    private Task OpenAppAsync(string app)
    {
        if (_executor.AppNeedsApproval(app))
        {
            bool approved;
            lock (_gate) approved = _allowlist.IsAppApproved(app);
            if (!approved) throw new NotApprovedException();
        }
        return _executor.OpenAppAsync(app);
    }

    private sealed class NotApprovedException : Exception;

    private void OnMessage(DeckMessage msg)
    {
        if (msg.Envelope.BodyCase == Envelope.BodyOneofCase.KeyEvent)
        {
            var ev = msg.Envelope.KeyEvent;
            if (ev.PageId == SideStrips.PageId)
            {
                if (ev.Press == PressType.Down) SideKey(ev.KeyId);
                return;
            }
            if (ev.Press is PressType.Long or PressType.Up)
            {
                ForwardToPlugin(ev.Press == PressType.Long ? "keyLong" : "keyUp", msg.DeviceId, ev.PageId, ev.KeyId);
                return;
            }
            if (ev.Press != PressType.Down) return;
            NotePage(msg.DeviceId, ev.PageId);
            if (PressKeys(msg.DeviceId, ev.PageId, ev.KeyId)) return;
            _ = RunBindingAsync(msg.DeviceId, ev.PageId, ev.KeyId);
        }
        else if (msg.Envelope.BodyCase == Envelope.BodyOneofCase.EncoderEvent)
        {
            var ev = msg.Envelope.EncoderEvent;
            if (ev.PageId == SideStrips.PageId)
            {
                if (ev.EncoderId == SideStrips.Volume) _ = TurnSideVolumeAsync(ev.Delta, ev.Pressed);
                return;
            }
            _ = HandleEncoderAsync(msg.DeviceId, ev.PageId, ev.EncoderId, ev.Delta, ev.Pressed, (int)ev.Layer);
        }
        else if (msg.Envelope.BodyCase == Envelope.BodyOneofCase.LayoutState)
        {
            // A layout became active on the deck: its tiles show nothing yet.
            lock (_gate) ForgetWidgets(msg.DeviceId);
            PluginTilesAppear(msg.DeviceId);
            if (_started)
            {
                _ = PollWidgetsAsync(force: true);
                _ = SendSideStateAsync(msg.DeviceId);
            }
        }
    }

    /// <summary>Other actions run when a key goes down; a plugin also hears that it is held or let go.</summary>
    private void ForwardToPlugin(string name, string deviceId, string pageId, string keyId)
    {
        HostAction? action;
        lock (_gate)
        {
            action = _configs.TryGetValue(deviceId, out var cfg)
                && cfg.Bindings.TryGetValue(HostActionsConfig.BindingKey(pageId, keyId), out var found)
                ? found
                : null;
        }
        if (action is { Kind: "plugin" }) _plugins?.DispatchKey(name, deviceId, pageId, keyId, action);
    }

    public async Task<ActionRunResult> HandleEncoderAsync(string deviceId, string pageId, string keyId, int delta, bool pressed,
        int layer = 0)
    {
        HostAction? action;
        lock (_gate)
        {
            action = _configs.TryGetValue(deviceId, out var cfg)
                && cfg.Bindings.TryGetValue(HostActionsConfig.BindingKey(pageId, keyId), out var found)
                ? found
                : null;
        }
        if (action is { Kind: "plugin" } && _plugins is not null)
        {
            _plugins.DispatchEncoder(deviceId, pageId, keyId, action, delta, layer, pressed);
            return new ActionRunResult(true);
        }
        if (action is null || action.Kind != "encoder") return new ActionRunResult(false, "not_configured");
        if (action.Mode == "volume")
        {
            return await ChangeVolumeAsync(deviceId, pageId, keyId,
                () => pressed ? _executor.ToggleMute() : _executor.ChangeVolume(delta * VolumeStepPercent)).ConfigureAwait(false);
        }
        if (action.Mode == "shell")
        {
            var cmd = pressed ? action.PressCommand : (delta > 0 ? action.CwCommand : (delta < 0 ? action.CcwCommand : ""));
            if (string.IsNullOrWhiteSpace(cmd)) return new ActionRunResult(true);
            bool approved;
            lock (_gate) approved = _allowlist.IsApproved(cmd, action.WorkingDir);
            if (!approved) return new ActionRunResult(false, "not_approved");
            var repeats = pressed ? 1 : Math.Min(Math.Abs(delta), 8);
            try
            {
                for (var i = 0; i < repeats; i++)
                    await _executor.RunShellAsync(cmd, action.WorkingDir.Length > 0 ? action.WorkingDir : null).ConfigureAwait(false);
            }
            catch
            {
                return new ActionRunResult(false, "execution_failed");
            }
        }
        return new ActionRunResult(true);
    }

    public async Task<ActionRunResult> RunBindingAsync(string deviceId, string pageId, string keyId)
    {
        HostAction? action;
        lock (_gate)
        {
            action = _configs.TryGetValue(deviceId, out var cfg)
                && cfg.Bindings.TryGetValue(HostActionsConfig.BindingKey(pageId, keyId), out var found)
                ? found
                : null;
        }
        if (action is null) return new ActionRunResult(false, "not_configured");
        if (action.Kind == "plugin" && _plugins is not null)
        {
            _plugins.DispatchKey("keyDown", deviceId, pageId, keyId, action);
            return new ActionRunResult(true);
        }
        if (action.Kind == "encoder") return await HandleEncoderAsync(deviceId, pageId, keyId, 0, pressed: true).ConfigureAwait(false);
        if (action.Kind == "widget")
        {
            if (action.Source == "volume")
                return await ChangeVolumeAsync(deviceId, pageId, keyId, _executor.ToggleMute).ConfigureAwait(false);
            await RefreshWidgetAsync(deviceId, pageId, keyId, action, force: true).ConfigureAwait(false);
            return new ActionRunResult(true);
        }
        if (action.Kind == "toggle")
        {
            var stateKey = $"{deviceId}/{pageId}/{keyId}";
            bool nextOn;
            lock (_gate) nextOn = !(_toggleStates.TryGetValue(stateKey, out var cur) && cur);
            // A toggle's steps are a "multi" action; run it as one, so that a failing step is an answer, not an exception.
            var stepRes = await ExecuteAsync(deviceId, new HostAction("multi") { Steps = nextOn ? (action.OnSteps ?? []) : (action.OffSteps ?? []) }).ConfigureAwait(false);
            if (!stepRes.Ok) return stepRes;
            lock (_gate) _toggleStates[stateKey] = nextOn;
            await _links.SendTrackedAsync(deviceId, new Envelope
            {
                TileUpdate = new TileUpdate { PageId = pageId, KeyId = keyId, ToggleState = nextOn },
            }).ConfigureAwait(false);
            return new ActionRunResult(true);
        }
        return await ExecuteAsync(deviceId, action).ConfigureAwait(false);
    }

    public async Task<ActionRunResult> ExecuteAsync(string deviceId, HostAction action)
    {
        try
        {
            switch (action.Kind)
            {
                case "openApp":
                    await OpenAppAsync(action.App).ConfigureAwait(false);
                    if (action.SwitchPageId.Length > 0) await SwitchPageAsync(deviceId, action.SwitchPageId).ConfigureAwait(false);
                    return new ActionRunResult(true);

                case "openUrl":
                    if (!HostStep.IsSafeUrl(action.Url) || !Uri.TryCreate(action.Url.Trim(), UriKind.Absolute, out var uri))
                        return new ActionRunResult(false, "invalid_url");
                    await _executor.OpenUrlAsync(uri).ConfigureAwait(false);
                    if (action.SwitchPageId.Length > 0) await SwitchPageAsync(deviceId, action.SwitchPageId).ConfigureAwait(false);
                    return new ActionRunResult(true);

                case "shell":
                {
                    bool approved;
                    lock (_gate) approved = _allowlist.IsApproved(action.Command, action.WorkingDir);
                    if (!approved) return new ActionRunResult(false, "not_approved");
                    await _executor.RunShellAsync(action.Command, action.WorkingDir.Length > 0 ? action.WorkingDir : null)
                        .ConfigureAwait(false);
                    if (action.SwitchPageId.Length > 0) await SwitchPageAsync(deviceId, action.SwitchPageId).ConfigureAwait(false);
                    return new ActionRunResult(true);
                }

                case "switchPage":
                    await SwitchPageAsync(deviceId, action.PageId).ConfigureAwait(false);
                    return new ActionRunResult(true);

                case "multi":
                    return await RunStepsAsync(deviceId, action.Steps ?? []).ConfigureAwait(false);

                default:
                    return new ActionRunResult(false, "not_configured");
            }
        }
        catch (NotApprovedException)
        {
            return new ActionRunResult(false, "not_approved");
        }
        catch
        {
            return new ActionRunResult(false, "execution_failed");
        }
    }

    private async Task<ActionRunResult> RunStepsAsync(string deviceId, IReadOnlyList<HostStep> steps)
    {
        foreach (var step in steps)
        {
            switch (step.Type)
            {
                case "openApp":
                    await OpenAppAsync(step.App).ConfigureAwait(false);
                    break;
                case "openUrl":
                    if (!HostStep.IsSafeUrl(step.Url) || !Uri.TryCreate(step.Url.Trim(), UriKind.Absolute, out var stepUri))
                        return new ActionRunResult(false, "invalid_url");
                    await _executor.OpenUrlAsync(stepUri).ConfigureAwait(false);
                    break;
                case "shell":
                {
                    bool approved;
                    lock (_gate) approved = _allowlist.IsApproved(step.Command, step.WorkingDir);
                    if (!approved) return new ActionRunResult(false, "not_approved");
                    await _executor.RunShellAsync(step.Command, step.WorkingDir.Length > 0 ? step.WorkingDir : null)
                        .ConfigureAwait(false);
                    break;
                }
                case "switchPage":
                    await SwitchPageAsync(deviceId, step.PageId).ConfigureAwait(false);
                    break;
                case "delay":
                    await _delay(step.Ms).ConfigureAwait(false);
                    break;
            }
        }
        return new ActionRunResult(true);
    }

    public void HandleActiveAppChanged(string? processOrBundle, string? appName)
    {
        foreach (var deck in _links.Decks)
        {
            if (deck.VersionMismatch) continue;
            string? targetPage = null;
            lock (_gate)
            {
                if (!_configs.TryGetValue(deck.DeviceId, out var cfg) || !cfg.AutoSwitchEnabled) continue;
                var rule = cfg.AppRules.FirstOrDefault(r => r.Matches(processOrBundle, appName));
                if (rule is null)
                {
                    _lastAutoPage.Remove(deck.DeviceId);
                    continue;
                }
                if (_lastAutoPage.TryGetValue(deck.DeviceId, out var prev) && prev == rule.PageId) continue;
                _lastAutoPage[deck.DeviceId] = rule.PageId;
                targetPage = rule.PageId;
            }
            if (targetPage is not null) _ = SwitchPageAsync(deck.DeviceId, targetPage);
        }
    }
}
