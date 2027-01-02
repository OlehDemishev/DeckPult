using System.Net;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace DeckPult.Core;

public enum UpdateState
{
    UpToDate,
    Available,
    /// <summary>The project has published no release yet.</summary>
    NoRelease,
    Failed,
}

public sealed record UpdateResult(UpdateState State, string Version = "", Uri? Page = null);

/// <summary>
/// Asks GitHub for the newest DeckPult release, only when the user presses "Check for Updates". Nothing else is sent than
/// the request itself; the release page link is built here, never taken from the answer.
/// </summary>
public static partial class UpdateCheck
{
    public static readonly Uri LatestUrl = new("https://api.github.com/repos/OlehDemishev/DeckPult/releases/latest");

    /// <summary>How the file for Windows ends. All parts of DeckPult share the releases (D-005), so one may come without
    /// it.</summary>
    public const string FileSuffix = "-win-x64.zip";

    private const string ReleasePage = "https://github.com/OlehDemishev/DeckPult/releases/tag/";

    /// <param name="fetch">Answer body and HTTP status; a fake in tests.</param>
    public static async Task<UpdateResult> CheckAsync(string current, Func<Uri, Task<(string Body, int Status)>>? fetch = null)
    {
        var failed = new UpdateResult(UpdateState.Failed);
        try
        {
            var (body, status) = await (fetch ?? DownloadAsync)(LatestUrl).ConfigureAwait(false);
            if (status == (int)HttpStatusCode.NotFound) return new UpdateResult(UpdateState.NoRelease);
            if (status != 200) return failed;
            using var answer = JsonDocument.Parse(body);
            var tag = answer.RootElement.GetProperty("tag_name").GetString();
            if (tag is null || tag.Length > 40 || !Tag().IsMatch(tag)) return failed;
            var version = tag.StartsWith('v') ? tag[1..] : tag;
            if (!IsNewer(version, current)) return new UpdateResult(UpdateState.UpToDate, version);
            var hasFile = answer.RootElement.TryGetProperty("assets", out var assets) && assets.ValueKind == JsonValueKind.Array
                && assets.EnumerateArray().Any(a => a.TryGetProperty("name", out var n)
                    && n.GetString()?.EndsWith(FileSuffix, StringComparison.Ordinal) == true);
            return hasFile
                ? new UpdateResult(UpdateState.Available, version, new Uri(ReleasePage + tag))
                : new UpdateResult(UpdateState.UpToDate, current);
        }
        catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or JsonException
                                       or KeyNotFoundException or InvalidOperationException)
        {
            return failed;
        }
    }

    /// <summary>By the numbers before any "-"; on equal numbers a version without a suffix is the newer one.</summary>
    public static bool IsNewer(string candidate, string current)
    {
        static (int[] Numbers, bool Suffix) Parts(string version)
        {
            var split = version.Split('-', 2);
            var numbers = split[0].Split('.').Select(n => int.TryParse(n, out var i) ? i : 0).Concat([0, 0, 0]).Take(3).ToArray();
            return (numbers, split.Length > 1);
        }
        var (a, b) = (Parts(candidate), Parts(current));
        for (var i = 0; i < 3; i++)
            if (a.Numbers[i] != b.Numbers[i]) return a.Numbers[i] > b.Numbers[i];
        return b.Suffix && !a.Suffix;
    }

    private static async Task<(string Body, int Status)> DownloadAsync(Uri url)
    {
        using var client = new HttpClient { Timeout = TimeSpan.FromSeconds(20), MaxResponseContentBufferSize = 1 << 20 };
        client.DefaultRequestHeaders.Add("Accept", "application/vnd.github+json");
        client.DefaultRequestHeaders.Add("User-Agent", "DeckPult");
        using var response = await client.GetAsync(url).ConfigureAwait(false);
        return (await response.Content.ReadAsStringAsync().ConfigureAwait(false), (int)response.StatusCode);
    }

    [GeneratedRegex(@"^v?\d+(\.\d+){0,2}(-[0-9A-Za-z.]+)?$")]
    private static partial Regex Tag();
}
