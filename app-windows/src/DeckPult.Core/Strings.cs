using System.Globalization;
using System.Text;
using System.Text.Json;

namespace DeckPult.Core;

/// <summary>
/// UI strings from the shared catalogs in <c>i18n/</c> (one JSON object per language, English is the source).
/// Lookup order: the chosen language, then English, then the key itself (so a missing string is visible, not blank).
/// <c>{name}</c> placeholders are replaced from the arguments; unknown placeholders are left as they are.
/// </summary>
public sealed class Strings
{
    public const string SourceLanguage = "en";

    private readonly IReadOnlyDictionary<string, string> _table;
    private readonly IReadOnlyDictionary<string, string> _fallback;

    /// <param name="catalogs">Language code ("en", "de", …) → key → text. Must contain English.</param>
    /// <param name="preferredLanguages">BCP 47 tags in the user's order, e.g. "uk-UA".</param>
    public Strings(IReadOnlyDictionary<string, IReadOnlyDictionary<string, string>> catalogs,
        IEnumerable<string> preferredLanguages)
    {
        Language = PickLanguage(catalogs.Keys, preferredLanguages);
        _table = catalogs.GetValueOrDefault(Language) ?? new Dictionary<string, string>();
        _fallback = catalogs.GetValueOrDefault(SourceLanguage) ?? new Dictionary<string, string>();
    }

    /// <summary>The language actually used, e.g. "de".</summary>
    public string Language { get; }

    public string this[string key] => Get(key);

    public string Get(string key, IReadOnlyDictionary<string, string>? args = null)
    {
        var text = _table.GetValueOrDefault(key) ?? _fallback.GetValueOrDefault(key) ?? key;
        return args is null ? text : Substitute(text, args);
    }

    /// <summary>Single pass, so a value that itself contains <c>{x}</c> is never expanded again.</summary>
    public static string Substitute(string text, IReadOnlyDictionary<string, string> args)
    {
        var result = new StringBuilder();
        var pos = 0;
        while (pos < text.Length)
        {
            var open = text.IndexOf('{', pos);
            var close = open < 0 ? -1 : text.IndexOf('}', open);
            if (close < 0) break;
            result.Append(text, pos, open - pos);
            var name = text.Substring(open + 1, close - open - 1);
            result.Append(args.TryGetValue(name, out var value) ? value : text.Substring(open, close - open + 1));
            pos = close + 1;
        }
        return result.Append(text, pos, text.Length - pos).ToString();
    }

    /// <summary>First preferred language whose base code ("uk" for "uk-UA") has a catalog; English otherwise.</summary>
    public static string PickLanguage(IEnumerable<string> available, IEnumerable<string> preferred)
    {
        var set = new HashSet<string>(available, StringComparer.Ordinal);
        foreach (var tag in preferred)
        {
            var code = tag.Split('-', '_')[0].ToLowerInvariant();
            if (set.Contains(code)) return code;
        }
        return SourceLanguage;
    }

    /// <summary>Catalogs embedded in this assembly from <c>i18n/*.json</c>.</summary>
    public static IReadOnlyDictionary<string, IReadOnlyDictionary<string, string>> BundledCatalogs()
    {
        var assembly = typeof(Strings).Assembly;
        var catalogs = new Dictionary<string, IReadOnlyDictionary<string, string>>();
        foreach (var name in assembly.GetManifestResourceNames())
        {
            if (!name.StartsWith("i18n/", StringComparison.Ordinal) || !name.EndsWith(".json", StringComparison.Ordinal))
                continue;
            using var stream = assembly.GetManifestResourceStream(name)!;
            var table = JsonSerializer.Deserialize<Dictionary<string, string>>(stream)
                ?? throw new InvalidDataException($"{name} is not a JSON object");
            catalogs[name["i18n/".Length..^".json".Length]] = table;
        }
        if (!catalogs.ContainsKey(SourceLanguage))
            throw new InvalidOperationException("en.json string catalog is not embedded in DeckPult.Core");
        return catalogs;
    }

    /// <summary>The bundled catalogs in the chosen language, else in the user's Windows display language.</summary>
    public static Strings System(string chosen = "") =>
        new(BundledCatalogs(), chosen.Length > 0 ? [chosen] : [CultureInfo.CurrentUICulture.Name]);
}
