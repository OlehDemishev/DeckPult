using System.Globalization;
using System.Security.Cryptography;
using System.Text;

namespace DeckPult.Core.Wifi;

/// <summary>The files of the web deck (<c>deck-web/dist</c>), read once. Only these paths exist: a request never reaches the disk.</summary>
public sealed class WebDeckFiles
{
    private const string ContentSecurityPolicy = "default-src 'none'; script-src 'self'; style-src 'self' 'unsafe-inline'; "
        + "img-src 'self' data: blob:; font-src 'self'; connect-src 'self' ws:; base-uri 'none'; form-action 'none'; "
        + "frame-ancestors 'none'";

    private static readonly Dictionary<string, string> Types = new(StringComparer.Ordinal)
    {
        [".html"] = "text/html; charset=utf-8", [".js"] = "text/javascript; charset=utf-8", [".css"] = "text/css; charset=utf-8",
        [".woff2"] = "font/woff2", [".png"] = "image/png", [".txt"] = "text/plain; charset=utf-8",
    };

    private readonly Dictionary<string, (string Type, byte[] Body)> _files;

    private WebDeckFiles(Dictionary<string, (string, byte[])> files) => _files = files;

    /// <summary>Null without a build of the web deck in <paramref name="folder"/>.</summary>
    public static WebDeckFiles? Load(string folder)
    {
        if (!Directory.Exists(folder)) return null;
        var files = new Dictionary<string, (string, byte[])>(StringComparer.Ordinal);
        foreach (var path in Directory.EnumerateFiles(folder, "*", SearchOption.AllDirectories))
        {
            if (Types.TryGetValue(Path.GetExtension(path), out var type))
                files["/" + Path.GetRelativePath(folder, path).Replace('\\', '/')] = (type, File.ReadAllBytes(path));
        }
        return files.ContainsKey("/index.html") ? new WebDeckFiles(files) : null;
    }

    /// <summary>The complete HTTP answer to a request for <paramref name="path"/>.</summary>
    public byte[] Response(string path)
    {
        var name = path.Split('?')[0];
        if (!_files.TryGetValue(name == "/" ? "/index.html" : name, out var file))
            return WebSocketUpgrade.Refusal(UpgradeOutcome.NotFound);
        var head = Encoding.ASCII.GetBytes(string.Create(CultureInfo.InvariantCulture,
            $"HTTP/1.1 200 OK\r\nContent-Type: {file.Type}\r\nContent-Length: {file.Body.Length}\r\n") +
            "Cache-Control: no-cache\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n" +
            $"Content-Security-Policy: {ContentSecurityPolicy}\r\nConnection: close\r\n\r\n");
        return [.. head, .. file.Body];
    }
}

/// <summary>What a tablet or phone needs to become a deck of this computer: shown as a QR code, never logged.</summary>
public sealed record WebDeckInvitation(string DeviceId, int Port, byte[] Key)
{
    /// <summary>The board id a web deck gives in its <c>Hello</c>.</summary>
    public const string BoardId = "web-deck";

    /// <summary>The key is in the fragment, which a browser does not send: it does not cross the network.</summary>
    public string Url(string host) =>
        $"http://{host}:{Port.ToString(CultureInfo.InvariantCulture)}/#{DeviceId}." +
        Convert.ToBase64String(Key).Replace('+', '-').Replace('/', '_').TrimEnd('=');

    /// <summary>"dp-02" and ten random hex digits: 02 marks a made-up MAC address, so it never equals a board's.</summary>
    public static string NewDeviceId() => "dp-02" + Convert.ToHexString(RandomNumberGenerator.GetBytes(5)).ToLowerInvariant();

    public override string ToString() => DeviceId;
}

/// <summary>The stored link keys plus those of web decks that were invited and have not connected yet.</summary>
internal sealed class InvitedKeys : ILinkKeyStore
{
    private readonly ILinkKeyStore stored;
    private readonly Dictionary<string, byte[]> _invited = new(StringComparer.Ordinal);

    public InvitedKeys(ILinkKeyStore kept) => stored = kept;

    public event Action? Changed
    {
        add => stored.Changed += value;
        remove => stored.Changed -= value;
    }

    public IReadOnlyCollection<string> DeviceIds
    {
        get { lock (_invited) return [.. stored.DeviceIds, .. _invited.Keys]; }
    }

    public byte[]? Get(string deviceId)
    {
        lock (_invited)
            if (_invited.TryGetValue(deviceId, out var key)) return key.ToArray();
        return stored.Get(deviceId);
    }

    public void Set(string deviceId, ReadOnlySpan<byte> key) => stored.Set(deviceId, key);

    public void Delete(string deviceId)
    {
        Withdraw(deviceId);
        stored.Delete(deviceId);
    }

    public void Invite(string deviceId, byte[] key)
    {
        lock (_invited) _invited[deviceId] = key.ToArray();
    }

    /// <summary>False if the deck was not (or is no longer) only invited.</summary>
    public bool Withdraw(string deviceId)
    {
        lock (_invited) return _invited.Remove(deviceId);
    }

    /// <summary>An invited web deck proved that it has the key: from now on it may always come back.</summary>
    public void Accept(string deviceId)
    {
        byte[]? key;
        lock (_invited)
            if (!_invited.TryGetValue(deviceId, out key)) return;
        stored.Set(deviceId, key);
        Withdraw(deviceId);
    }
}
