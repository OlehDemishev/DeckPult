using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using Google.Protobuf;

namespace DeckPult.Core.Layouts;

/// <summary>What the app keeps about one deck (docs/EDITOR.md, "App side"). Owned by <see cref="LayoutSync"/>.</summary>
public sealed class DeckRecord(string deviceId)
{
    public string DeviceId { get; } = deviceId;

    /// <summary>Chosen by the user; null = the default name.</summary>
    public string? Name { get; set; }

    /// <summary>The deck's last Hello.</summary>
    public Hello? Hello { get; set; }

    public LayoutDocument? Layout { get; set; }

    /// <summary>Last revision known to be equal here and on the deck; 0 = none.</summary>
    public uint SyncedRevision { get; set; }

    public bool Edited { get; set; }
    public bool SendRequested { get; set; }

    public DeckRecord Clone() => new(DeviceId)
    {
        Name = Name,
        Hello = Hello?.Clone(),
        Layout = Layout,
        SyncedRevision = SyncedRevision,
        Edited = Edited,
        SendRequested = SendRequested,
    };
}

/// <summary>
/// Files under the app's data folder: <c>decks/&lt;device_id&gt;.json</c> and <c>icons/&lt;icon_id&gt;.dpi</c>. Every write
/// goes to a temporary file that is then renamed over the old one. A file that cannot be read is renamed to
/// <c>*.bad</c> (never overwritten) and logged. Ids are checked against their exact form before they become part of a
/// path. Thread-safe.
/// </summary>
public sealed class LayoutStore
{
    private const string TempSuffix = ".tmp";
    private static readonly JsonParser Parser = new(JsonParser.Settings.Default.WithIgnoreUnknownFields(true));
    private readonly ILinkLog _log;
    private readonly object _gate = new();

    public LayoutStore(string dataDirectory, ILinkLog log)
    {
        _log = log;
        DecksDirectory = Path.Combine(dataDirectory, "decks");
        IconsDirectory = Path.Combine(dataDirectory, "icons");
    }

    public string DecksDirectory { get; }
    public string IconsDirectory { get; }

    /// <summary>Reads every deck file; unreadable ones become <c>*.bad</c>. Removes temporary files of interrupted writes.</summary>
    public IReadOnlyList<DeckRecord> LoadDecks()
    {
        lock (_gate)
        {
            Directory.CreateDirectory(DecksDirectory);
            Directory.CreateDirectory(IconsDirectory);
            RemoveTemporaryFiles(DecksDirectory);
            RemoveTemporaryFiles(IconsDirectory);
            var records = new List<DeckRecord>();
            foreach (var path in Directory.EnumerateFiles(DecksDirectory, "*.json").Order(StringComparer.Ordinal))
            {
                var deviceId = Path.GetFileNameWithoutExtension(path);
                if (!SessionCore.IsWellFormedDeviceId(deviceId))
                {
                    _log.Write(LogLevel.Warning, $"layout store: ignoring {Path.GetFileName(path)} (not a device id)");
                    continue;
                }
                try
                {
                    records.Add(ReadDeck(deviceId, File.ReadAllBytes(path)));
                }
                catch (Exception ex) when (ex is LayoutException or JsonException or InvalidProtocolBufferException
                                               or InvalidJsonException or FormatException or InvalidOperationException
                                               or InvalidCastException or DecoderFallbackException)
                {
                    MarkBad(path, ex.GetType().Name);
                }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
                {
                    // A file we cannot open now is left alone (it may be locked by a backup tool), not marked bad.
                    _log.Write(LogLevel.Warning, $"layout store: cannot read {Path.GetFileName(path)} ({ex.GetType().Name})");
                }
            }
            return records;
        }
    }

    /// <summary>Writes the deck's file. Throws <see cref="IOException"/> or <see cref="UnauthorizedAccessException"/>.</summary>
    public void SaveDeck(DeckRecord record)
    {
        var path = DeckPath(record.DeviceId);
        var json = new JsonObject
        {
            ["deviceId"] = record.DeviceId,
            ["name"] = record.Name,
            ["hello"] = record.Hello is null ? null : JsonNode.Parse(JsonFormatter.Default.Format(record.Hello)),
            ["syncedRevision"] = record.SyncedRevision,
            ["edited"] = record.Edited,
            ["sendRequested"] = record.SendRequested,
            ["layout"] = record.Layout?.ToJson(),
        };
        var bytes = Encoding.UTF8.GetBytes(json.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
        lock (_gate)
        {
            Directory.CreateDirectory(DecksDirectory);
            WriteAtomic(path, bytes);
        }
    }

    public void DeleteDeck(string deviceId)
    {
        var path = DeckPath(deviceId);
        lock (_gate) File.Delete(path);
    }

    public bool HasIcon(string iconId)
    {
        var path = IconPath(iconId);
        lock (_gate) return File.Exists(path);
    }

    /// <summary>The icon's bytes, checked against its id; null if absent. A damaged file becomes <c>*.bad</c>.</summary>
    public byte[]? ReadIcon(string iconId)
    {
        var path = IconPath(iconId);
        lock (_gate)
        {
            if (!File.Exists(path)) return null;
            var bytes = File.ReadAllBytes(path);
            if (IconFile.Problem(iconId, bytes) is null) return bytes;
            MarkBad(path, "icon does not fit its id");
            return null;
        }
    }

    /// <summary>Stores a valid icon file under its id (once; an icon never changes) and returns the id.</summary>
    /// <exception cref="ArgumentException">The file is not a valid icon.</exception>
    public string PutIcon(byte[] file)
    {
        if (IconFile.Problem(file) is { } problem) throw new ArgumentException(problem, nameof(file));
        var id = IconFile.IdOf(file);
        PutIcon(id, file);
        return id;
    }

    /// <summary>Stores an icon received under <paramref name="iconId"/>; false (nothing stored) if it does not fit the id.</summary>
    public bool PutIcon(string iconId, byte[] file)
    {
        if (IconFile.Problem(iconId, file) is not null) return false;
        var path = IconPath(iconId);
        lock (_gate)
        {
            Directory.CreateDirectory(IconsDirectory);
            if (File.Exists(path) && IconFile.Problem(iconId, File.ReadAllBytes(path)) is null) return true;
            WriteAtomic(path, file);
            return true;
        }
    }

    /// <summary>Deletes stored icons that are not in <paramref name="used"/>. Returns how many.</summary>
    public int DeleteIconsExcept(IReadOnlySet<string> used)
    {
        var deleted = 0;
        lock (_gate)
        {
            if (!Directory.Exists(IconsDirectory)) return 0;
            foreach (var path in Directory.EnumerateFiles(IconsDirectory, "*.dpi"))
            {
                var id = Path.GetFileNameWithoutExtension(path);
                if (!IconFile.IsUploadedId(id) || used.Contains(id)) continue;
                try
                {
                    File.Delete(path);
                    deleted++;
                }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
                {
                    _log.Write(LogLevel.Warning, $"layout store: cannot delete icon {id} ({ex.GetType().Name})");
                }
            }
        }
        return deleted;
    }

    private string DeckPath(string deviceId)
    {
        if (!SessionCore.IsWellFormedDeviceId(deviceId)) throw new ArgumentException("not a device id", nameof(deviceId));
        return Path.Combine(DecksDirectory, deviceId + ".json");
    }

    private string IconPath(string iconId)
    {
        if (!IconFile.IsUploadedId(iconId)) throw new ArgumentException("not an uploaded icon id", nameof(iconId));
        return Path.Combine(IconsDirectory, iconId + ".dpi");
    }

    private static DeckRecord ReadDeck(string deviceId, byte[] bytes)
    {
        var text = new UTF8Encoding(false, true).GetString(bytes);
        if (JsonNode.Parse(text) is not JsonObject obj) throw new FormatException("not a JSON object");
        if ((string?)obj["deviceId"] != deviceId) throw new FormatException("device id does not match the file name");
        var record = new DeckRecord(deviceId)
        {
            Name = (string?)obj["name"],
            Hello = obj["hello"] is JsonObject hello ? Parser.Parse<Hello>(hello.ToJsonString()) : null,
            SyncedRevision = LayoutDocument.TryUInt(obj["syncedRevision"], out var synced) ? synced : throw new FormatException("syncedRevision"),
            Edited = (bool?)obj["edited"] ?? false,
            SendRequested = (bool?)obj["sendRequested"] ?? false,
            Layout = obj["layout"] is { } layout ? LayoutDocument.FromJson(layout) : null,
        };
        if (record.Hello is { } h && h.DeviceId != deviceId) throw new FormatException("Hello of another deck");
        return record;
    }

    private void MarkBad(string path, string why)
    {
        var target = path + ".bad";
        for (var n = 2; File.Exists(target); n++) target = $"{path}.{n}.bad";
        try
        {
            File.Move(path, target);
            _log.Write(LogLevel.Warning, $"layout store: {Path.GetFileName(path)} cannot be read ({why}); kept as {Path.GetFileName(target)}");
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            _log.Write(LogLevel.Warning, $"layout store: {Path.GetFileName(path)} cannot be read ({why}) nor renamed ({ex.GetType().Name})");
        }
    }

    private static void WriteAtomic(string path, byte[] bytes)
    {
        var temp = $"{path}.{Guid.NewGuid():N}{TempSuffix}";
        try
        {
            using (var stream = new FileStream(temp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            {
                stream.Write(bytes);
                stream.Flush(flushToDisk: true);
            }
            File.Move(temp, path, overwrite: true);
        }
        catch
        {
            try
            {
                File.Delete(temp);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
            }
            throw;
        }
    }

    private void RemoveTemporaryFiles(string directory)
    {
        foreach (var path in Directory.EnumerateFiles(directory, "*" + TempSuffix))
        {
            try
            {
                File.Delete(path);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                _log.Write(LogLevel.Debug, $"layout store: cannot remove {Path.GetFileName(path)}");
            }
        }
    }
}
