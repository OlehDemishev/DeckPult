using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;

namespace DeckPult.Core.Plugins;

/// <summary>
/// Settings of all plugins: mail passwords, tokens and device keys are among them. One JSON file
/// (<c>pluginId → protected JSON, base64</c>), written atomically, encrypted by <see cref="ISecretProtector"/>. Never log
/// what passes through here. Not thread-safe; <see cref="PluginHub"/> calls it under its lock.
/// </summary>
public sealed class PluginSettings
{
    private readonly string _path;
    private readonly ISecretProtector _protector;
    private readonly ILinkLog _log;
    private readonly Dictionary<string, string> _stored;
    private readonly Dictionary<string, JsonObject> _plain = new(StringComparer.Ordinal);

    public PluginSettings(string path, ISecretProtector protector, ILinkLog log)
    {
        _path = path;
        _protector = protector;
        _log = log;
        _stored = Load();
        foreach (var (id, text) in _stored)
        {
            try
            {
                if (JsonNode.Parse(_protector.Unprotect(Convert.FromBase64String(text))) is JsonObject settings) _plain[id] = settings;
            }
            catch (Exception ex) when (ex is CryptographicException or FormatException or JsonException)
            {
                // Kept in the file until the plugin's settings are saved anew.
                _log.Write(LogLevel.Warning, $"settings of plugin {id} cannot be read ({ex.GetType().Name})");
            }
        }
    }

    /// <summary>A copy; empty if there are none.</summary>
    public JsonObject Get(string pluginId) => _plain.TryGetValue(pluginId, out var s) ? (JsonObject)s.DeepClone() : new JsonObject();

    public bool Has(string pluginId) => _plain.ContainsKey(pluginId);

    /// <summary>Fields that are not among the changes stay as they are. Returns a copy of all of them.</summary>
    /// <exception cref="IOException">Not saved; the settings are as before. Also <see cref="UnauthorizedAccessException"/> and <see cref="CryptographicException"/>.</exception>
    public JsonObject Merge(string pluginId, JsonObject changes)
    {
        var next = Get(pluginId);
        foreach (var (name, value) in changes) next[name] = value?.DeepClone();
        var text = Convert.ToBase64String(_protector.Protect(JsonSerializer.SerializeToUtf8Bytes<JsonNode>(next)));
        var file = new Dictionary<string, string>(_stored, StringComparer.Ordinal) { [pluginId] = text };
        Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
        var temp = _path + ".tmp";
        File.WriteAllText(temp, JsonSerializer.Serialize(file));
        File.Move(temp, _path, overwrite: true);
        _stored[pluginId] = text;
        _plain[pluginId] = next;
        return (JsonObject)next.DeepClone();
    }

    private Dictionary<string, string> Load()
    {
        try
        {
            if (File.Exists(_path) && JsonSerializer.Deserialize<Dictionary<string, string>>(File.ReadAllText(_path)) is { } data)
                return new(data.Where(e => e.Value is not null), StringComparer.Ordinal);
        }
        catch (JsonException)
        {
            // Never overwritten: it may hold keys that exist nowhere else.
            var bad = $"{_path}.{DateTime.UtcNow:yyyyMMddHHmmss}.bad";
            File.Move(_path, bad, overwrite: true);
            _log.Write(LogLevel.Warning, $"plugin settings file is damaged, kept as {Path.GetFileName(bad)}");
        }
        return new(StringComparer.Ordinal);
    }
}
