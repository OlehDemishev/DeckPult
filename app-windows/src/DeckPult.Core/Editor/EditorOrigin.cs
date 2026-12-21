namespace DeckPult.Core.Editor;

/// <summary>
/// Where the editor's page may come from (docs/EDITOR.md, "App side"): the files bundled with the app under
/// <c>https://editor.deckpult.invalid/</c>, or in debug builds Vite's dev server on localhost. The window accepts
/// messages and navigation only for that one origin.
/// </summary>
public sealed class EditorOrigin
{
    public const string VirtualHostName = "editor.deckpult.invalid";
    public const string DevUrlVariable = "DECKPULT_EDITOR_URL";

    private EditorOrigin(Uri start)
    {
        Start = start;
        Origin = start.GetLeftPart(UriPartial.Authority);
    }

    /// <summary>The bundled editor.</summary>
    public static EditorOrigin Bundled { get; } = new(new Uri($"https://{VirtualHostName}/index.html"));

    /// <summary>The page to open.</summary>
    public Uri Start { get; }

    /// <summary>Scheme, host and port, e.g. <c>https://editor.deckpult.invalid</c>.</summary>
    public string Origin { get; }

    public bool IsDevServer => this != Bundled;

    /// <summary>
    /// <c>DECKPULT_EDITOR_URL</c>: only <c>http://localhost:&lt;port&gt;</c> or <c>http://127.0.0.1:&lt;port&gt;</c>, with an
    /// optional <c>/</c> and nothing else. Anything else gives null (the bundled editor is used).
    /// </summary>
    public static EditorOrigin? FromDevUrl(string? value)
    {
        if (string.IsNullOrEmpty(value)) return null;
        if (!Uri.TryCreate(value, UriKind.Absolute, out var uri)) return null;
        if (uri.Scheme != Uri.UriSchemeHttp || uri.Host is not ("localhost" or "127.0.0.1") || uri.IsDefaultPort) return null;
        if (uri.PathAndQuery != "/" || uri.Fragment.Length > 0 || uri.UserInfo.Length > 0) return null;
        var text = value.TrimEnd('/');
        if (text != $"http://{uri.Host}:{uri.Port}") return null; // no other spelling (case, leading zeros, …)
        return new EditorOrigin(new Uri($"http://{uri.Host}:{uri.Port}/"));
    }

    /// <summary>The address belongs to this origin (same scheme, host and port).</summary>
    public bool Contains(string? address)
    {
        if (address is null || !Uri.TryCreate(address, UriKind.Absolute, out var uri)) return false;
        if (uri.Scheme is not ("http" or "https")) return false;
        return string.Equals(uri.GetLeftPart(UriPartial.Authority), Origin, StringComparison.OrdinalIgnoreCase)
               && uri.UserInfo.Length == 0;
    }
}
