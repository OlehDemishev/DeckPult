namespace DeckPult.Core.Actions;

/// <summary>
/// The applications the editor offers on Windows: the shortcuts of the Start menu. An entry's path is the shortcut,
/// its id the name of the program the shortcut starts (as the foreground window's process is named), "" if unknown.
/// </summary>
public static class StartMenuApps
{
    private const int MaxDepth = 4;
    private const int MaxApps = 2000;

    /// <param name="folders">The "Programs" folders of the Start menu, the user's first.</param>
    /// <param name="targetOf">The file a shortcut starts, or null.</param>
    public static IReadOnlyList<InstalledAppInfo> List(IEnumerable<string> folders, Func<string, string?> targetOf)
    {
        var byName = new Dictionary<string, InstalledAppInfo>(StringComparer.OrdinalIgnoreCase);
        foreach (var folder in folders)
        {
            foreach (var shortcut in Shortcuts(folder, 0))
            {
                if (byName.Count >= MaxApps) break;
                var name = Path.GetFileNameWithoutExtension(shortcut);
                if (name.Length == 0 || byName.ContainsKey(name)) continue;
                string? target;
                try
                {
                    target = targetOf(shortcut);
                }
                catch (Exception)
                {
                    target = null;
                }
                // Help files, web links and uninstallers are no applications.
                if (target is { Length: > 0 } && !target.EndsWith(".exe", StringComparison.OrdinalIgnoreCase)) continue;
                var id = target is { Length: > 0 } ? Path.GetFileNameWithoutExtension(WindowsFileName(target)) : "";
                if (IsUninstaller(name) || IsUninstaller(id)) continue;
                byName[name] = new InstalledAppInfo(name, id, shortcut);
            }
        }
        return byName.Values.OrderBy(a => a.Name, StringComparer.OrdinalIgnoreCase).ToList();
    }

    private static IEnumerable<string> Shortcuts(string folder, int depth)
    {
        string[] files;
        string[] folders;
        try
        {
            files = Directory.GetFiles(folder, "*.lnk");
            folders = depth < MaxDepth ? Directory.GetDirectories(folder) : [];
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            yield break;
        }
        foreach (var file in files) yield return file;
        foreach (var sub in folders)
            foreach (var file in Shortcuts(sub, depth + 1)) yield return file;
    }

    /// <summary>The last part of a Windows path, also where "\" is no separator (tests on other systems).</summary>
    private static string WindowsFileName(string path) => path[(path.LastIndexOfAny(['\\', '/']) + 1)..];

    private static bool IsUninstaller(string name) =>
        name.StartsWith("unins", StringComparison.OrdinalIgnoreCase) || name.Contains("uninstall", StringComparison.OrdinalIgnoreCase);
}
