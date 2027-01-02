using DeckPult.Core.Display;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using DeckPult.Tests.Actions;
using DeckPult.Tests.Link;

namespace DeckPult.Tests.Display;

/// <summary>The Mac app's DeckDisplaySettingsTests, against the Windows service.</summary>
public sealed class DeckDisplayTests : IDisposable
{
    private const string Id = "dp-a1b2c3d4e5f6";
    private readonly string _root = Directory.CreateTempSubdirectory("deckpult-display").FullName;
    private readonly FakeActionLinks _links = new();
    private readonly FakeTimeProvider _time = new();
    // The wall clock runs with the fake clock; At() sets it, as a user or summer time would.
    private DateTime _set = new(2027, 1, 2, 12, 0, 0);
    private DateTimeOffset _setAt;

    public DeckDisplayTests() => _setAt = _time.GetUtcNow();

    private DateTime Now() => _set + (_time.GetUtcNow() - _setAt);

    public void Dispose() => Directory.Delete(_root, recursive: true);

    private DeckDisplayService Make(string? language = null) =>
        new(_root, _links, _time, new NullLog(), language, Now);

    private sealed class NullLog : ILinkLog
    {
        public void Write(LogLevel level, string message) { }
    }

    private void Connect() => _links.DeckList.Add(new DeckSnapshot(Id, new Hello(), LinkKind.Usb, [LinkKind.Usb], false));

    private List<SettingsUpdate> Updates()
    {
        lock (_links.Sent) return _links.Sent.Select(s => s.Body.SettingsUpdate).OfType<SettingsUpdate>().ToList();
    }

    private void At(int hour, int minute = 0) =>
        (_set, _setAt) = (new DateTime(2027, 1, 2, hour, minute, 0), _time.GetUtcNow());

    private void Linked() => _links.Emit(Id, new Envelope { LayoutState = new LayoutState() });

    private void Press(string key) => _links.Emit(Id,
        new Envelope { KeyEvent = new KeyEvent { PageId = "@side", KeyId = key, Press = PressType.Down } });

    [Fact]
    public void AChangeIsSentKeptAndSentAgainByANewRun()
    {
        Connect();
        using (var service = Make())
        {
            service.Start();
            // Never set here: the deck keeps its own values, nothing is sent.
            Linked();
            Assert.Empty(Updates());
            Assert.Equal(DeckDisplaySettings.FirmwareDefault, service.SettingsFor(Id));

            service.Set(new DeckDisplaySettings(40, 600), Id);
            service.Set(new DeckDisplaySettings(40, 600), Id);
            var update = Assert.Single(Updates());
            Assert.Equal((40u, 600u, "off", false), (update.Brightness, update.SleepAfterS, update.Screensaver, update.Light));
            Assert.Equal(12u * 3600, update.ClockS);
        }
        using var again = Make();
        again.Start();
        Assert.Equal(new DeckDisplaySettings(40, 600), again.SettingsFor(Id));
        Linked();
        Assert.Equal(40u, Updates()[^1].Brightness);
    }

    [Fact]
    public void EveryDeckLearnsTheAppsLanguageAndNothingElse()
    {
        Connect();
        using var service = Make("uk");
        service.Start();
        Linked();
        var update = Assert.Single(Updates());
        Assert.Equal("uk", update.Language);
        Assert.False(update.HasBrightness || update.HasSleepAfterS || update.HasLight);
    }

    [Fact]
    public void ADeckCanFollowTheComputersColours()
    {
        Connect();
        using var service = Make();
        var changes = 0;
        service.AppearanceChanged += () => changes++;
        service.Start();
        service.Set(new DeckDisplaySettings(40, 0, DeckAppearance.System), Id);
        service.SystemIsLight = true;
        service.SystemIsLight = false;
        service.Set(new DeckDisplaySettings(40, 0, DeckAppearance.Light), Id);
        service.SystemIsLight = true;
        Assert.Equal([false, true, false, true], Updates().Select(u => u.Light));
        Assert.True(service.IsLight(Id));
        Assert.False(service.IsLight("dp-000000000000"));
        Assert.Equal(4, changes);
    }

    [Fact]
    public void ADeckFollowsItsScheduleAndItsKeyHoldsUntilTheNextChange()
    {
        Connect();
        using var service = Make();
        service.Start();
        service.Set(new DeckDisplaySettings(40, 0, DeckAppearance.Schedule, new LightHours(8 * 60, 19 * 60 + 30)), Id);
        Assert.True(Updates()[^1].Light);
        At(19, 29);
        service.Check();
        Assert.True(service.IsLight(Id));
        At(19, 30);
        service.Check();
        Assert.False(Updates()[^1].Light);

        Press("light");
        Assert.True(service.IsLight(Id));
        Assert.Equal(DeckAppearance.Schedule, service.SettingsFor(Id).Appearance);
        Assert.True(Make().IsLight(Id)); // also after a restart
        At(8);
        service.Check();
        Assert.Null(service.SettingsFor(Id).SwitchedFrom);
        Assert.True(service.IsLight(Id));
        At(20);
        service.Check();
        Assert.False(service.IsLight(Id));

        // With fixed colours the key changes the setting itself.
        service.Set(new DeckDisplaySettings(40, 0, DeckAppearance.Light), Id);
        Press("dark");
        Assert.Equal(DeckAppearance.Dark, service.SettingsFor(Id).Appearance);
    }

    [Fact]
    public void OverNightADeckGetsLessLightAndItsOwnInTheMorning()
    {
        Connect();
        using var service = Make();
        service.Start();
        service.Set(new DeckDisplaySettings(80, 0, nightDim: new NightDim(20, 22 * 60, 7 * 60)), Id);
        Assert.Equal(80u, Updates()[^1].Brightness);
        var sent = Updates().Count;
        service.Check();
        Assert.Equal(sent, Updates().Count(u => u.HasBrightness));
        At(22);
        service.Check();
        Assert.Equal(20u, Updates().Last(u => u.HasBrightness).Brightness);
        At(7);
        service.Check();
        Assert.Equal(80u, Updates().Last(u => u.HasBrightness).Brightness);
        // The hours are kept; night never makes a deck brighter than the day.
        At(3);
        Assert.Equal(20, Make().SettingsFor(Id).BrightnessAt(3 * 60));
        Assert.Equal(10, new DeckDisplaySettings(10, 0, nightDim: NightDim.Standard).BrightnessAt(3 * 60));
    }

    [Fact]
    public void ADeckIsToldTheTimeAgainOnlyWhenItsCountIsOff()
    {
        Connect();
        using var service = Make();
        service.Start();
        service.Set(new DeckDisplaySettings(80, 60, clockWhenIdle: true), Id);
        Assert.Equal("clock", Updates()[^1].Screensaver);
        service.Check();
        Assert.Single(Updates());
        // Summer time: told again at once, with nothing but the time.
        At(13);
        service.Check();
        Assert.Equal(13u * 3600, Updates()[^1].ClockS);
        Assert.False(Updates()[^1].HasBrightness);
        // And after an hour in any case (the timer does it by itself).
        _time.Advance(TimeSpan.FromMinutes(59));
        Assert.Equal(2, Updates().Count);
        _time.Advance(TimeSpan.FromMinutes(2));
        Assert.Equal(3, Updates().Count);
    }

    [Fact]
    public void ADeckWithOtherFirmwareGetsNothing()
    {
        _links.DeckList.Add(new DeckSnapshot(Id, new Hello(), LinkKind.Usb, [LinkKind.Usb], VersionMismatch: true));
        using var service = Make("de");
        service.Start();
        service.Set(new DeckDisplaySettings(50, 0), Id);
        Linked();
        Assert.Empty(Updates());
    }

    [Fact]
    public void ADamagedOrForeignFileIsHandled()
    {
        var file = Path.Combine(_root, "deck-settings.json");
        File.WriteAllText(file, "{not json");
        Assert.Equal(DeckDisplaySettings.FirmwareDefault, Make().SettingsFor(Id));
        // The Mac app's format; an appearance this version does not know means dark.
        File.WriteAllText(file, "{\"format\":1,\"decks\":{\"" + Id
            + "\":{\"appearance\":\"sepia\",\"brightness\":70,\"sleepAfterSeconds\":60}}}");
        Assert.Equal(new DeckDisplaySettings(70, 60), Make().SettingsFor(Id));
    }

    [Fact]
    public void ValuesStayInTheDecksRange()
    {
        Assert.Equal(new DeckDisplaySettings(5, 0), new DeckDisplaySettings(0, -5));
        Assert.Equal(100, new DeckDisplaySettings(300, 999_999).Brightness);
        var night = new LightHours(22 * 60, 6 * 60);
        Assert.True(night.IsLight(23 * 60) && night.IsLight(0) && !night.IsLight(6 * 60) && !night.IsLight(12 * 60));
    }
}
