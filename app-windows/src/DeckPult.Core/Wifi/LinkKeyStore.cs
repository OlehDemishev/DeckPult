using System.Security.Cryptography;
using System.Text.Json;
using DeckPult.Core.Link;

namespace DeckPult.Core.Wifi;

/// <summary>Per-deck Wi-Fi link keys (LINK.md, "Set-up"). Never log what passes through here.</summary>
public interface ILinkKeyStore
{
    /// <summary>A copy of the deck's key, or null. The caller zeroes it after use.</summary>
    byte[]? Get(string deviceId);

    void Set(string deviceId, ReadOnlySpan<byte> key);

    /// <summary>Removes the key; the deck can no longer connect over Wi-Fi.</summary>
    void Delete(string deviceId);

    IReadOnlyCollection<string> DeviceIds { get; }

    /// <summary>A key was added or deleted. Raised outside any lock.</summary>
    event Action? Changed;
}

/// <summary>Encrypts secrets at rest. Windows: DPAPI for the current user; tests: a stand-in.</summary>
public interface ISecretProtector
{
    byte[] Protect(byte[] plain);

    /// <summary>Throws <see cref="CryptographicException"/> if the data cannot be decrypted (other user, damage).</summary>
    byte[] Unprotect(byte[] protectedData);
}

/// <summary>
/// Keys in one JSON file (<c>deviceId → protected key, base64</c>), written atomically. Plain keys live in memory only
/// while in use; the file holds what <see cref="ISecretProtector"/> made of them.
/// </summary>
public sealed class FileLinkKeyStore : ILinkKeyStore
{
    private readonly string _path;
    private readonly ISecretProtector _protector;
    private readonly ILinkLog _log;
    private readonly object _gate = new();
    private Dictionary<string, string> _entries;

    public FileLinkKeyStore(string path, ISecretProtector protector, ILinkLog log)
    {
        _path = path;
        _protector = protector;
        _log = log;
        _entries = Load();
    }

    public event Action? Changed;

    public IReadOnlyCollection<string> DeviceIds
    {
        get
        {
            lock (_gate) return _entries.Keys.ToList();
        }
    }

    public byte[]? Get(string deviceId)
    {
        string? stored;
        lock (_gate) _entries.TryGetValue(deviceId, out stored);
        if (stored is null) return null;
        try
        {
            var key = _protector.Unprotect(Convert.FromBase64String(stored));
            if (key.Length == WifiHandshake.KeyLength) return key;
            CryptographicOperations.ZeroMemory(key);
        }
        catch (Exception ex) when (ex is CryptographicException or FormatException)
        {
        }
        _log.Write(LogLevel.Warning, $"link key of {deviceId} cannot be read; set up Wi-Fi again");
        return null;
    }

    public void Set(string deviceId, ReadOnlySpan<byte> key)
    {
        if (key.Length != WifiHandshake.KeyLength) throw new ArgumentException("link key must be 32 bytes");
        var plain = key.ToArray();
        string stored;
        try
        {
            stored = Convert.ToBase64String(_protector.Protect(plain));
        }
        finally
        {
            CryptographicOperations.ZeroMemory(plain);
        }
        lock (_gate)
        {
            var next = new Dictionary<string, string>(_entries, StringComparer.Ordinal) { [deviceId] = stored };
            Save(next);
            _entries = next;
        }
        Changed?.Invoke();
    }

    public void Delete(string deviceId)
    {
        lock (_gate)
        {
            if (!_entries.ContainsKey(deviceId)) return;
            var next = new Dictionary<string, string>(_entries, StringComparer.Ordinal);
            next.Remove(deviceId);
            Save(next);
            _entries = next;
        }
        Changed?.Invoke();
    }

    private Dictionary<string, string> Load()
    {
        try
        {
            if (!File.Exists(_path)) return new(StringComparer.Ordinal);
            var data = JsonSerializer.Deserialize<Dictionary<string, string>>(File.ReadAllText(_path));
            return data is null ? new(StringComparer.Ordinal) : new(data, StringComparer.Ordinal);
        }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException)
        {
            _log.Write(LogLevel.Warning, $"link key file unreadable ({ex.GetType().Name}); starting without keys");
            return new(StringComparer.Ordinal);
        }
    }

    private void Save(Dictionary<string, string> entries)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(_path)!);
        var temp = _path + ".tmp";
        File.WriteAllText(temp, JsonSerializer.Serialize(entries));
        File.Move(temp, _path, overwrite: true);
    }
}

/// <summary>Keys in memory only (tests).</summary>
public sealed class MemoryLinkKeyStore : ILinkKeyStore
{
    private readonly Dictionary<string, byte[]> _keys = new(StringComparer.Ordinal);
    private readonly object _gate = new();

    public event Action? Changed;

    public IReadOnlyCollection<string> DeviceIds
    {
        get
        {
            lock (_gate) return _keys.Keys.ToList();
        }
    }

    public byte[]? Get(string deviceId)
    {
        lock (_gate) return _keys.TryGetValue(deviceId, out var key) ? key.ToArray() : null;
    }

    public void Set(string deviceId, ReadOnlySpan<byte> key)
    {
        if (key.Length != WifiHandshake.KeyLength) throw new ArgumentException("link key must be 32 bytes");
        lock (_gate) _keys[deviceId] = key.ToArray();
        Changed?.Invoke();
    }

    public void Delete(string deviceId)
    {
        bool removed;
        lock (_gate) removed = _keys.Remove(deviceId);
        if (removed) Changed?.Invoke();
    }
}

/// <summary><c>HelloAck.host_id</c>: a random UUID made once per installation and kept in a small file.</summary>
public static class HostIdFile
{
    public static string LoadOrCreate(string path)
    {
        try
        {
            if (File.Exists(path) && Guid.TryParse(File.ReadAllText(path).Trim(), out var existing))
                return existing.ToString("D");
        }
        catch (IOException)
        {
        }
        var id = Guid.NewGuid().ToString("D");
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllText(path, id);
        return id;
    }
}
