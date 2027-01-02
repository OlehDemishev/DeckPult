using System.Globalization;
using System.Text.Json;
using DeckPult.Core.Link;
using DeckPult.Protocol;

namespace DeckPult.Core;

/// <summary>The place whose weather the decks show. Chosen by the user; the computer's own location is never read.</summary>
public sealed record WeatherCity(string Name, string Region, double Latitude, double Longitude);

/// <summary>One field of the weather panel (docs/ARCHITECTURE.md, "Panels"): ready-made texts and the name of a sign.</summary>
public sealed record WeatherField(string Key, string Label = "", string Value = "", string Icon = "");

/// <summary>
/// Weather for the panel that a swipe down opens on a deck (D-052), from Open-Meteo (open-meteo.com: no account, no key).
/// The service learns the typed city name and then the coordinates of the chosen city, nothing else. The Mac app's
/// <c>WeatherService</c>, with the same <c>weather.json</c>.
/// </summary>
public sealed class WeatherService : IDisposable
{
    public const string Page = "@weather";
    private const int Hours = 5;
    private static readonly TimeSpan RefreshAfter = TimeSpan.FromMinutes(30);
    private static readonly TimeSpan RetryAfter = TimeSpan.FromMinutes(5);
    private static readonly JsonSerializerOptions Json = new() { PropertyNamingPolicy = JsonNamingPolicy.CamelCase };

    private readonly object _gate = new();
    private readonly string _file;
    private readonly IDeckLinks _links;
    private readonly string _language;
    private readonly CultureInfo _culture;
    private readonly bool _metric;
    private readonly Func<string, IReadOnlyDictionary<string, string>?, string> _text;
    private readonly Func<Uri, CancellationToken, Task<string>> _fetch;
    private readonly TimeProvider _time;
    private readonly ILinkLog _log;
    private WeatherCity? _city;
    private IReadOnlyList<WeatherField> _report = [];
    private CancellationTokenSource? _loop;
    private long _updatedAt;

    public WeatherService(string root, IDeckLinks links, string language,
        Func<string, IReadOnlyDictionary<string, string>?, string> text, TimeProvider time, ILinkLog log,
        Func<Uri, CancellationToken, Task<string>>? fetch = null, CultureInfo? culture = null, bool? metric = null)
    {
        _file = Path.Combine(root, "weather.json");
        _links = links;
        _language = language;
        _text = text;
        _time = time;
        _log = log;
        _fetch = fetch ?? DownloadAsync;
        _culture = culture ?? CultureInfo.CurrentCulture;
        _metric = metric ?? (culture is null ? RegionInfo.CurrentRegion.IsMetric : true);
        try
        {
            _city = JsonSerializer.Deserialize<WeatherCity>(File.ReadAllText(_file), Json);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
        }
    }

    public WeatherCity? City
    {
        get { lock (_gate) return _city; }
    }

    /// <summary>What the decks show; empty until the first answer.</summary>
    public IReadOnlyList<WeatherField> Report
    {
        get { lock (_gate) return _report; }
    }

    public void Start()
    {
        _links.MessageReceived += OnMessage;
        Restart();
    }

    public void Dispose()
    {
        _links.MessageReceived -= OnMessage;
        lock (_gate)
        {
            _loop?.Cancel();
            _loop = null;
        }
    }

    /// <summary>After sleep: the wait stood still meanwhile.</summary>
    public void SystemDidWake()
    {
        lock (_gate)
            if (_updatedAt != 0 && _time.GetElapsedTime(_updatedAt) < RefreshAfter) return;
        Restart();
    }

    /// <summary>Cities called <paramref name="name"/>, the biggest match first. Throws if there is no usable answer.</summary>
    public async Task<IReadOnlyList<WeatherCity>> SearchAsync(string name)
    {
        var body = await _fetch(Url("geocoding-api.open-meteo.com", "/v1/search",
            ("count", "8"), ("language", _language), ("name", name)), CancellationToken.None).ConfigureAwait(false);
        using var answer = JsonDocument.Parse(body);
        if (!answer.RootElement.TryGetProperty("results", out var results)) return [];
        return results.EnumerateArray().Select(place =>
        {
            var called = place.GetProperty("name").GetString() ?? "";
            var region = new[] { "admin1", "country" }
                .Select(key => place.TryGetProperty(key, out var v) ? v.GetString() : null)
                .Where(v => !string.IsNullOrEmpty(v) && v != called);
            return new WeatherCity(called, string.Join(", ", region), place.GetProperty("latitude").GetDouble(),
                place.GetProperty("longitude").GetDouble());
        }).ToList();
    }

    /// <summary>Null turns the weather off and clears it on the decks. Throws if it cannot be saved.</summary>
    public void SetCity(WeatherCity? city)
    {
        if (city is not null)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_file)!);
            File.WriteAllText(_file, JsonSerializer.Serialize(city, Json));
        }
        else File.Delete(_file);
        lock (_gate)
        {
            _city = city;
            _updatedAt = 0;
            // Not the old city's weather under the new choice.
            _report = [new WeatherField("now"), new WeatherField("time")];
        }
        Send();
        Restart();
    }

    private void Restart()
    {
        CancellationToken stop;
        lock (_gate)
        {
            _loop?.Cancel();
            _loop = null;
            if (_city is null) return;
            _loop = new CancellationTokenSource();
            stop = _loop.Token;
        }
        _ = Task.Run(async () =>
        {
            try
            {
                while (!stop.IsCancellationRequested)
                {
                    var ok = await RefreshAsync(stop).ConfigureAwait(false);
                    await Task.Delay(ok ? RefreshAfter : RetryAfter, _time, stop).ConfigureAwait(false);
                }
            }
            catch (OperationCanceledException)
            {
            }
        });
    }

    /// <summary>Asks once. False if there was no usable answer; the decks then keep what they have, with its time.</summary>
    public async Task<bool> RefreshAsync(CancellationToken stop = default)
    {
        if (City is not { } city) return false;
        try
        {
            var body = await _fetch(Url("api.open-meteo.com", "/v1/forecast",
                ("current", "temperature_2m,apparent_temperature,weather_code,wind_speed_10m,is_day"),
                ("daily", "weather_code,temperature_2m_max,temperature_2m_min"), ("forecast_days", "2"),
                ("forecast_hours", (Hours + 1).ToString(CultureInfo.InvariantCulture)),
                ("hourly", "temperature_2m,weather_code,is_day"),
                ("latitude", city.Latitude.ToString("F2", CultureInfo.InvariantCulture)),
                ("longitude", city.Longitude.ToString("F2", CultureInfo.InvariantCulture)),
                ("temperature_unit", _metric ? "celsius" : "fahrenheit"), ("timeformat", "unixtime"), ("timezone", "auto"),
                ("wind_speed_unit", _metric ? "kmh" : "mph")), stop).ConfigureAwait(false);
            var fields = Fields(body, city);
            lock (_gate)
            {
                // The city may have changed while the answer was on its way.
                if (stop.IsCancellationRequested || city != _city) return false;
                _updatedAt = _time.GetTimestamp();
                _report = fields;
            }
            Send();
            return true;
        }
        catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or JsonException
                                       or KeyNotFoundException or InvalidOperationException or FormatException)
        {
            if (!stop.IsCancellationRequested) _log.Write(LogLevel.Warning, $"no weather ({ex.GetType().Name})");
            return false;
        }
    }

    private static Uri Url(string host, string path, params (string Name, string Value)[] query) =>
        new($"https://{host}{path}?" + string.Join('&', query.Select(q => $"{q.Name}={Uri.EscapeDataString(q.Value)}")));

    private static async Task<string> DownloadAsync(Uri url, CancellationToken stop)
    {
        using var client = new HttpClient { Timeout = TimeSpan.FromSeconds(20), MaxResponseContentBufferSize = 1 << 20 };
        client.DefaultRequestHeaders.Add("User-Agent", "DeckPult");
        return await client.GetStringAsync(url, stop).ConfigureAwait(false);
    }

    // ---- from the answer to the panel ----

    private IReadOnlyList<WeatherField> Fields(string body, WeatherCity city)
    {
        using var answer = JsonDocument.Parse(body);
        var root = answer.RootElement;
        var current = root.GetProperty("current");
        var offset = TimeSpan.FromSeconds(root.GetProperty("utc_offset_seconds").GetInt32());
        var code = current.GetProperty("weather_code").GetInt32();
        var speed = Text(_metric ? "weather.kmh" : "weather.mph", "speed",
            ((int)Math.Round(current.GetProperty("wind_speed_10m").GetDouble(), MidpointRounding.AwayFromZero))
                .ToString(CultureInfo.InvariantCulture));
        var fields = new List<WeatherField>
        {
            new("now", city.Name, Degrees(current.GetProperty("temperature_2m")),
                Icon(code, current.GetProperty("is_day").GetInt32() != 0)),
            new("text", _text(TextKey(code), null)),
            new("feel", _text("weather.feels_like", new Dictionary<string, string>
            {
                ["temperature"] = Degrees(current.GetProperty("apparent_temperature")), ["wind"] = speed,
            })),
        };
        // The first hour is the current one. Times are those of the city.
        var hourly = root.GetProperty("hourly");
        var times = hourly.GetProperty("time");
        var count = new[] { "time", "temperature_2m", "weather_code", "is_day" }.Min(n => hourly.GetProperty(n).GetArrayLength());
        for (var i = 1; i <= Hours; i++)
        {
            var field = new WeatherField($"h{i}");
            if (i < count)
            {
                var at = DateTimeOffset.FromUnixTimeSeconds((long)times[i].GetDouble()).ToOffset(offset);
                field = new WeatherField($"h{i}", Clock(at, minutes: false), Degrees(hourly.GetProperty("temperature_2m")[i]),
                    Icon(hourly.GetProperty("weather_code")[i].GetInt32(), hourly.GetProperty("is_day")[i].GetInt32() != 0));
            }
            fields.Add(field);
        }
        var daily = root.GetProperty("daily");
        var tomorrow = new WeatherField("tomorrow", _text("weather.tomorrow", null));
        if (new[] { "weather_code", "temperature_2m_min", "temperature_2m_max" }.All(n => daily.GetProperty(n).GetArrayLength() > 1))
        {
            tomorrow = tomorrow with
            {
                Value = $"{Degrees(daily.GetProperty("temperature_2m_min")[1])} – {Degrees(daily.GetProperty("temperature_2m_max")[1])}",
                Icon = Icon(daily.GetProperty("weather_code")[1].GetInt32(), day: true),
            };
        }
        fields.Add(tomorrow);
        // Last: it tells the deck that the report is complete.
        fields.Add(new WeatherField("time", Text("weather.updated", "time", Clock(_time.GetLocalNow(), minutes: true))));
        return fields;
    }

    private string Text(string key, string name, string value) => _text(key, new Dictionary<string, string> { [name] = value });

    /// <summary>"15" or "3 PM"; with minutes "15:04" or "3:04 PM".</summary>
    private string Clock(DateTimeOffset at, bool minutes)
    {
        var twelve = _culture.DateTimeFormat.ShortTimePattern.Contains('h');
        var format = twelve ? (minutes ? "h:mm tt" : "h tt") : (minutes ? "HH:mm" : "HH");
        return at.ToString(format, CultureInfo.InvariantCulture);
    }

    private static string Degrees(JsonElement value) =>
        ((int)Math.Round(value.GetDouble(), MidpointRounding.AwayFromZero)).ToString(CultureInfo.InvariantCulture) + "°";

    /// <summary>WMO weather codes, as listed in Open-Meteo's documentation.</summary>
    public static string Icon(int code, bool day) => code switch
    {
        0 or 1 => day ? "clear" : "night",
        2 => day ? "partly" : "partly_night",
        45 or 48 => "fog",
        (>= 51 and <= 67) or (>= 80 and <= 82) => "rain",
        (>= 71 and <= 77) or 85 or 86 => "snow",
        >= 95 and <= 99 => "storm",
        _ => "cloud",
    };

    public static string TextKey(int code) => code switch
    {
        0 => "weather.clear",
        1 => "weather.mostly_clear",
        2 => "weather.partly_cloudy",
        45 or 48 => "weather.fog",
        >= 51 and <= 57 => "weather.drizzle",
        65 or 67 or 82 => "weather.heavy_rain",
        (>= 61 and <= 66) or 80 or 81 => "weather.rain",
        (>= 71 and <= 77) or 85 or 86 => "weather.snow",
        >= 95 and <= 99 => "weather.storm",
        _ => "weather.cloudy",
    };

    // ---- to the decks ----

    private void OnMessage(DeckMessage message)
    {
        if (message.Envelope.BodyCase == Envelope.BodyOneofCase.LayoutState) Send(message.DeviceId);
    }

    private void Send(string? only = null)
    {
        var report = Report;
        if (report.Count == 0) return;
        var decks = _links.Decks.Where(d => !d.VersionMismatch && (only is null || d.DeviceId == only)).ToList();
        _ = Task.Run(async () =>
        {
            foreach (var deck in decks)
                foreach (var field in report)
                    await _links.SendTrackedAsync(deck.DeviceId, new Envelope
                    {
                        TileUpdate = new TileUpdate
                        {
                            PageId = Page, KeyId = field.Key, Label = field.Label, ValueText = field.Value, IconId = field.Icon,
                        },
                    }).ConfigureAwait(false);
        });
    }
}
