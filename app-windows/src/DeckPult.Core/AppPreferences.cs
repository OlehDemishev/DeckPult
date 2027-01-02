using System.Text.Json;

namespace DeckPult.Core;

/// <summary>What the app itself is set to, in <c>preferences.json</c> next to the log.</summary>
/// <param name="Language">"" = the language of Windows, else a catalog's code.</param>
/// <param name="GuideShown">The first-run guide opened once and does not open by itself again.</param>
public sealed record AppPreferences(string Language = "", bool GuideShown = false)
{
    private static readonly JsonSerializerOptions Json = new() { PropertyNamingPolicy = JsonNamingPolicy.CamelCase };
    public static IReadOnlyList<string> Languages { get; } = ["en", "de", "uk"];

    /// <summary>A missing or unreadable file means the defaults.</summary>
    public static AppPreferences Load(string root)
    {
        try
        {
            var read = JsonSerializer.Deserialize<AppPreferences>(System.IO.File.ReadAllText(File(root)), Json);
            if (read is not null) return Languages.Contains(read.Language) ? read : read with { Language = "" };
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
        }
        return new AppPreferences();
    }

    public void Save(string root)
    {
        Directory.CreateDirectory(root);
        System.IO.File.WriteAllText(File(root), JsonSerializer.Serialize(this, Json));
    }

    private static string File(string root) => Path.Combine(root, "preferences.json");
}
