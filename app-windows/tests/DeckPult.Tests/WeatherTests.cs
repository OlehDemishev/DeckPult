using System.Globalization;
using DeckPult.Core;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using DeckPult.Tests.Actions;
using DeckPult.Tests.Layouts;
using DeckPult.Tests.Link;

namespace DeckPult.Tests;

public sealed class WeatherTests : IDisposable
{
    private const string Id = "dp-a1b2c3d4e5f6";
    private readonly string _root = Directory.CreateTempSubdirectory("deckpult-weather").FullName;
    private readonly FakeActionLinks _links = new();
    private readonly List<Uri> _asked = [];
    private string _answer = "";

    public void Dispose() => Directory.Delete(_root, recursive: true);

    private sealed class NullLog : ILinkLog
    {
        public void Write(LogLevel level, string message) { }
    }

    private WeatherService Make() => new(_root, _links, "en",
        (key, args) => key + string.Concat(args?.Values.Select(v => " " + v) ?? []), new FakeTimeProvider(), new NullLog(),
        (url, _) =>
        {
            lock (_asked) _asked.Add(url);
            return Task.FromResult(_answer);
        }, CultureInfo.GetCultureInfo("de-DE"), metric: true);

    private const string Forecast =
        "{\"utc_offset_seconds\":3600," +
        "\"current\":{\"temperature_2m\":2.5,\"apparent_temperature\":-1.4,\"wind_speed_10m\":12.2,\"weather_code\":2,\"is_day\":0}," +
        "\"hourly\":{\"time\":[0,3600],\"temperature_2m\":[2,3],\"weather_code\":[0,61],\"is_day\":[1,1]}," +
        "\"daily\":{\"weather_code\":[0,95],\"temperature_2m_max\":[5,6],\"temperature_2m_min\":[0,1]}}";

    [Fact]
    public async Task TheReportOfTheChosenCityGoesToTheDecks()
    {
        _links.DeckList.Add(new DeckSnapshot(Id, new Hello(), LinkKind.Usb, [LinkKind.Usb], false));
        using var weather = Make();
        Assert.Null(weather.City);
        Assert.False(await weather.RefreshAsync());
        _answer = Forecast;
        weather.SetCity(new WeatherCity("Bonn", "Germany", 50.7353, 7.1022));
        await TestWaits.UntilAsync(() => weather.Report.Count > 2);
        var report = weather.Report.ToDictionary(f => f.Key);
        Assert.Equal(("Bonn", "3°", "partly_night"), (report["now"].Label, report["now"].Value, report["now"].Icon));
        Assert.Equal("weather.feels_like -1° weather.kmh 12", report["feel"].Label);
        Assert.Equal(("02", "3°", "rain"), (report["h1"].Label, report["h1"].Value, report["h1"].Icon));
        Assert.Equal("", report["h5"].Value);
        Assert.Equal(("1° – 6°", "storm"), (report["tomorrow"].Value, report["tomorrow"].Icon));
        Assert.Equal("time", weather.Report[^1].Key);
        await TestWaits.UntilAsync(() => { lock (_links.Sent) return _links.Sent.Any(s => s.Body.TileUpdate.ValueText == "3°"); });
        lock (_asked) Assert.Contains("latitude=50.74&longitude=7.10", _asked[^1].Query);
        // Kept for the next run; off again forgets it.
        using (var again = Make()) Assert.Equal("Bonn", again.City!.Name);
        weather.SetCity(null);
        using var off = Make();
        Assert.Null(off.City);
    }

    [Fact]
    public async Task CitiesAreFoundWithTheirRegion()
    {
        _answer = "{\"results\":[{\"name\":\"Bonn\",\"admin1\":\"NRW\",\"country\":\"Germany\",\"latitude\":50.7,\"longitude\":7.1}]}";
        using var weather = Make();
        Assert.Equal(new WeatherCity("Bonn", "NRW, Germany", 50.7, 7.1), Assert.Single(await weather.SearchAsync("Bonn & co")));
        lock (_asked) Assert.Contains("name=Bonn%20%26%20co", _asked[^1].AbsoluteUri);
        _answer = "{}";
        Assert.Empty(await weather.SearchAsync("x"));
    }
}
