namespace DeckPult.Core.Display;

/// <summary>Dark or light colours on a deck; <c>System</c> follows this computer, <c>Schedule</c> the clock.</summary>
public enum DeckAppearance
{
    Dark,
    Light,
    System,
    Schedule,
}

/// <summary>When a deck on a schedule is light, in minutes after midnight. Light over night is allowed.</summary>
public sealed record LightHours
{
    public int LightFrom { get; }
    public int DarkFrom { get; }

    public LightHours(int lightFrom, int darkFrom)
    {
        LightFrom = Math.Clamp(lightFrom, 0, 24 * 60 - 1);
        DarkFrom = Math.Clamp(darkFrom, 0, 24 * 60 - 1);
    }

    public static LightHours Standard { get; } = new(7 * 60, 20 * 60);

    /// <summary>Two equal times leave no dark hours.</summary>
    public bool IsLight(int minute) => LightFrom < DarkFrom
        ? minute >= LightFrom && minute < DarkFrom
        : minute >= LightFrom || minute < DarkFrom;
}

/// <summary>
/// Less light over night: from <see cref="From"/> to <see cref="To"/> (minutes after midnight) the deck gets
/// <see cref="Brightness"/> in place of its own, if that is lower.
/// </summary>
public sealed record NightDim
{
    public int Brightness { get; }
    public int From { get; }
    public int To { get; }

    public NightDim(int brightness, int from, int to)
    {
        Brightness = Math.Clamp(brightness, 5, 100);
        From = Math.Clamp(from, 0, 24 * 60 - 1);
        To = Math.Clamp(to, 0, 24 * 60 - 1);
    }

    public static NightDim Standard { get; } = new(20, 22 * 60, 7 * 60);

    /// <summary>Two equal times mean all day.</summary>
    public bool IsNight(int minute) => new LightHours(From, To).IsLight(minute);
}

/// <summary>
/// What the app sets on a deck's screen. The firmware applies these (<c>SettingsUpdate</c>); the deck does not report
/// them back, so this computer keeps what it last set and sends it again whenever the deck connects.
/// </summary>
public sealed record DeckDisplaySettings
{
    /// <summary>5…100: a deck at 0 would look switched off.</summary>
    public int Brightness { get; }

    /// <summary>0 means never.</summary>
    public int SleepAfterSeconds { get; }

    public DeckAppearance Appearance { get; init; }
    public LightHours LightHours { get; init; }

    /// <summary>
    /// Set while the user's own choice on the deck stands against the automatic one: the automatic value they switched
    /// away from. It ends when the automatic value changes.
    /// </summary>
    public bool? SwitchedFrom { get; init; }

    /// <summary>Null = the same brightness day and night.</summary>
    public NightDim? NightDim { get; init; }

    /// <summary>A sleeping deck shows the time, dimmed, in place of a dark screen.</summary>
    public bool ClockWhenIdle { get; init; }

    public DeckDisplaySettings(int brightness, int sleepAfterSeconds, DeckAppearance appearance = DeckAppearance.Dark,
        LightHours? lightHours = null, bool? switchedFrom = null, NightDim? nightDim = null, bool clockWhenIdle = false)
    {
        Brightness = Math.Clamp(brightness, 5, 100);
        SleepAfterSeconds = Math.Clamp(sleepAfterSeconds, 0, 24 * 3600);
        Appearance = appearance;
        LightHours = lightHours ?? LightHours.Standard;
        SwitchedFrom = switchedFrom;
        NightDim = nightDim;
        ClockWhenIdle = clockWhenIdle;
    }

    public static DeckDisplaySettings FirmwareDefault { get; } = new(100, 0);
    public static IReadOnlyList<int> SleepChoices { get; } = [0, 60, 300, 600, 1800, 3600];

    /// <summary>Dark or light changes without the user.</summary>
    public bool IsAutomatic => Appearance is DeckAppearance.System or DeckAppearance.Schedule;

    /// <summary>The same settings with another brightness, kept in the deck's range.</summary>
    public DeckDisplaySettings WithBrightness(int brightness) =>
        new(brightness, SleepAfterSeconds, Appearance, LightHours, SwitchedFrom, NightDim, ClockWhenIdle);

    /// <summary>What the screen is set to at this minute of the day.</summary>
    public int BrightnessAt(int minute) =>
        NightDim is { } night && night.IsNight(minute) ? Math.Min(Brightness, night.Brightness) : Brightness;
}
