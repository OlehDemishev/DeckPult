namespace DeckPult.Core.Actions;

/// <summary>
/// Finds the application a host action names, and says whether it is an installed one.
///
/// Opening an application runs its code. One in the usual folders (Program Files, the Start menu, ...) was put there by
/// the user or the system. One anywhere else, such as a download, needs the user's approval on this computer first,
/// like a shell command (D-034): layouts and presets from other people can name any path.
/// </summary>
public sealed class AppLocator
{
    public abstract record Location;
    public sealed record Installed(string Path) : Location;
    public sealed record Elsewhere(string Path) : Location;
    public sealed record Missing : Location;

    private static readonly string[] Extensions = [".exe", ".lnk"];

    private readonly IReadOnlyList<string> _installedFolders;
    private readonly Func<IReadOnlyList<InstalledAppInfo>> _apps;

    /// <param name="installedFolders">Folders whose applications open without approval.</param>
    /// <param name="apps">The applications offered in the editor; a name or id is looked up among them.</param>
    public AppLocator(IEnumerable<string> installedFolders, Func<IReadOnlyList<InstalledAppInfo>> apps)
    {
        _installedFolders = installedFolders.Where(f => f.Length > 0).Select(WithSeparator).ToList();
        _apps = apps;
    }

    /// <summary><paramref name="query"/> is a full path, or the id or name of a listed application.</summary>
    public Location Locate(string? query)
    {
        query = query?.Trim() ?? "";
        if (query.Length == 0 || query.Contains('\0')) return new Missing();
        if (Path.IsPathFullyQualified(query)) return Judge(query);
        // "..\..\Temp\evil" is no name.
        if (query.IndexOfAny(['/', '\\', ':']) >= 0) return new Missing();
        var bare = Extensions.FirstOrDefault(e => query.EndsWith(e, StringComparison.OrdinalIgnoreCase)) is { } ext
            ? query[..^ext.Length]
            : query;
        foreach (var name in new[] { query, bare })
        {
            var apps = _apps();
            var found = apps.FirstOrDefault(a => a.BundleId.Length > 0 && Same(a.BundleId, name))
                ?? apps.FirstOrDefault(a => Same(a.Name, name));
            if (found is not null) return Judge(found.Path);
        }
        return new Missing();
    }

    private Location Judge(string path)
    {
        string full;
        try
        {
            // Without "." and "..", so that "C:\Program Files\..\Temp\x.exe" counts as what it is.
            full = Path.GetFullPath(path);
        }
        catch (Exception ex) when (ex is ArgumentException or NotSupportedException or PathTooLongException)
        {
            return new Missing();
        }
        if (!Extensions.Any(e => full.EndsWith(e, StringComparison.OrdinalIgnoreCase)) || !File.Exists(full)) return new Missing();
        return _installedFolders.Any(f => full.StartsWith(f, StringComparison.OrdinalIgnoreCase)) ? new Installed(full) : new Elsewhere(full);
    }

    private static bool Same(string a, string b) => string.Equals(a, b, StringComparison.OrdinalIgnoreCase);

    private static string WithSeparator(string folder) =>
        folder.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar) + Path.DirectorySeparatorChar;
}
