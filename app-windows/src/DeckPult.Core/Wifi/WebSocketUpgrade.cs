using System.Net.WebSockets;
using System.Security.Cryptography;
using System.Text;

namespace DeckPult.Core.Wifi;

public enum UpgradeOutcome
{
    Accept,
    /// <summary>400: not a WebSocket upgrade, or malformed.</summary>
    BadRequest,
    /// <summary>403: carries an <c>Origin</c> header (a web page in a browser).</summary>
    Forbidden,
    /// <summary>404: any path but <c>/deck</c>.</summary>
    NotFound,
    /// <summary>A request for a file of the web deck's page (only with a web deck).</summary>
    Page,
}

/// <summary>
/// The few lines of HTTP/1.1 a WebSocket server needs (RFC 6455, section 4.2), strict on purpose: GET, exactly the
/// path <c>/deck</c>, no Origin, version 13, a 16-byte key. Everything else is refused.
/// </summary>
public static class WebSocketUpgrade
{
    private const string AcceptGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

    /// <summary>Reads the request head up to the empty line. Null if the stream ends or the head exceeds <paramref name="maxBytes"/>.</summary>
    /// <remarks>Reads byte by byte so nothing after the head is consumed; a head is a few hundred bytes.</remarks>
    public static async Task<string?> ReadHeadAsync(Stream stream, int maxBytes, CancellationToken cancellationToken)
    {
        var buffer = new byte[maxBytes];
        var one = new byte[1];
        var length = 0;
        while (length < maxBytes)
        {
            if (await stream.ReadAsync(one, cancellationToken).ConfigureAwait(false) == 0) return null;
            buffer[length++] = one[0];
            if (length >= 4 && buffer[length - 4] == '\r' && buffer[length - 3] == '\n'
                && buffer[length - 2] == '\r' && buffer[length - 1] == '\n')
                return Encoding.Latin1.GetString(buffer, 0, length);
        }
        return null;
    }

    public static UpgradeOutcome Check(string head, string path, out string? secWebSocketKey) =>
        Check(head, path, out secWebSocketKey, out _);

    /// <param name="webDeck">This server also hands out the web deck (D-091): plain requests ask for its files, and its page
    /// may connect. No other web page may.</param>
    /// <param name="requested">The path asked for, for <see cref="UpgradeOutcome.Page"/>.</param>
    public static UpgradeOutcome Check(string head, string path, out string? secWebSocketKey, out string requested, bool webDeck = false)
    {
        requested = "";
        secWebSocketKey = null;
        var lines = head.Split("\r\n");
        var request = lines[0].Split(' ');
        if (request.Length != 3 || request[2] != "HTTP/1.1") return UpgradeOutcome.BadRequest;

        var headers = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var line in lines.Skip(1))
        {
            if (line.Length == 0) continue;
            var colon = line.IndexOf(':');
            if (colon <= 0 || line[0] is ' ' or '\t') return UpgradeOutcome.BadRequest;
            var name = line[..colon].Trim();
            if (headers.ContainsKey(name)) return UpgradeOutcome.BadRequest; // no duplicates, no ambiguity
            headers[name] = line[(colon + 1)..].Trim();
        }

        // Order matters for the answer, not for safety: a browser page is refused whatever it asked for.
        var host = headers.GetValueOrDefault("Host");
        if (headers.ContainsKey("Sec-WebSocket-Origin")) return UpgradeOutcome.Forbidden;
        if (headers.TryGetValue("Origin", out var origin)
            && !(webDeck && host is not null && IsLocal(host) && origin.Equals("http://" + host, StringComparison.OrdinalIgnoreCase)))
            return UpgradeOutcome.Forbidden;
        if (webDeck && !headers.ContainsKey("Upgrade") && request[1] != path)
        {
            if (request[0] != "GET" || host is null || !IsLocal(host)) return UpgradeOutcome.BadRequest;
            requested = request[1];
            return UpgradeOutcome.Page;
        }
        if (request[1] != path) return UpgradeOutcome.NotFound;
        if (request[0] != "GET") return UpgradeOutcome.BadRequest;
        if (!headers.TryGetValue("Upgrade", out var upgrade) || !upgrade.Equals("websocket", StringComparison.OrdinalIgnoreCase))
            return UpgradeOutcome.BadRequest;
        if (!headers.TryGetValue("Connection", out var connection)
            || !connection.Split(',').Any(t => t.Trim().Equals("upgrade", StringComparison.OrdinalIgnoreCase)))
            return UpgradeOutcome.BadRequest;
        if (!headers.TryGetValue("Sec-WebSocket-Version", out var version) || version != "13") return UpgradeOutcome.BadRequest;
        if (!headers.TryGetValue("Sec-WebSocket-Key", out var key)) return UpgradeOutcome.BadRequest;
        Span<byte> decoded = stackalloc byte[24];
        if (!Convert.TryFromBase64String(key, decoded, out var n) || n != 16) return UpgradeOutcome.BadRequest;
        secWebSocketKey = key;
        return UpgradeOutcome.Accept;
    }

    /// <summary>
    /// An IPv4 address or a name of the local network. Any other name could be a web site that points to this computer
    /// ("DNS rebinding").
    /// </summary>
    public static bool IsLocal(string host)
    {
        var parts = host.ToLowerInvariant().Split(':');
        if (parts.Length > 2 || parts.Length == 2 && !ushort.TryParse(parts[1], out _)) return false;
        var name = parts[0];
        if (name == "localhost" || name.EndsWith(".local", StringComparison.Ordinal) && name.Length > 6) return true;
        var numbers = name.Split('.');
        return numbers.Length == 4 && numbers.All(n => byte.TryParse(n, out _));
    }

    public static string AcceptValue(string secWebSocketKey) =>
        Convert.ToBase64String(SHA1.HashData(Encoding.ASCII.GetBytes(secWebSocketKey + AcceptGuid)));

    public static byte[] SwitchingProtocols(string secWebSocketKey) => Encoding.ASCII.GetBytes(
        "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        + $"Sec-WebSocket-Accept: {AcceptValue(secWebSocketKey)}\r\n\r\n");

    public static byte[] Refusal(UpgradeOutcome outcome) => Encoding.ASCII.GetBytes(outcome switch
    {
        UpgradeOutcome.Forbidden => "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
        UpgradeOutcome.NotFound => "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
        _ => "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
    });

    /// <summary>
    /// Reads one binary message of at most <paramref name="maxBytes"/> into <paramref name="buffer"/>. Returns its length,
    /// or -1 when the peer closed. Throws <see cref="InvalidDataException"/> for a text message or one that is too long;
    /// the oversized rest is never buffered.
    /// </summary>
    public static async Task<int> ReceiveMessageAsync(WebSocket socket, byte[] buffer, int maxBytes, CancellationToken cancellationToken)
    {
        var length = 0;
        while (true)
        {
            // Ask for one byte more than allowed so an oversized message is detected without reading it all.
            var room = Math.Min(maxBytes + 1 - length, buffer.Length - length);
            if (room <= 0) throw new InvalidDataException("message too long");
            var result = await socket.ReceiveAsync(new ArraySegment<byte>(buffer, length, room), cancellationToken).ConfigureAwait(false);
            if (result.MessageType == WebSocketMessageType.Close) return -1;
            if (result.MessageType != WebSocketMessageType.Binary) throw new InvalidDataException("text message");
            length += result.Count;
            if (length > maxBytes) throw new InvalidDataException("message too long");
            if (result.EndOfMessage) return length;
        }
    }
}
