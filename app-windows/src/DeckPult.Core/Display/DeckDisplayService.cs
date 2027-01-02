using System.Text.Json;
using System.Text.Json.Serialization;
using DeckPult.Core.Link;
using DeckPult.Protocol;

namespace DeckPult.Core.Display;

/// <summary>
/// Keeps each deck's screen settings in <c>&lt;root&gt;\deck-settings.json</c> and sends them: on a change, and after
/// the deck reported its layout (it has just linked or restarted). The Mac app's
/// <c>DeckDisplaySettingsService</c>, with the same file format. Thread-safe.
/// </summary>
public sealed class DeckDisplayService : IDisposable
{
    private const int Format = 1;
    private const string SidePage = "@side";
    private static readonly TimeSpan Tick = TimeSpan.FromSeconds(10);

    private static readonly JsonSerializerOptions Json = new()
    {
        WriteIndented = true,
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
    };

    private readonly object _gate = new();
    private readonly IDeckLinks _links;
    private readonly string _file;
    private readonly TimeProvider _time;
    private readonly ILinkLog _log;
    private readonly string? _language;
    private readonly Func<DateTime> _now;
    private readonly Dictionary<string, DeckDisplaySettings> _stored;
    /// <summary>What each deck on a schedule was last told, before the user's own switch.</summary>
    private readonly Dictionary<string, bool> _scheduled = new(StringComparer.Ordinal);
    /// <summary>The brightness each deck with night hours was last given.</summary>
    private readonly Dictionary<string, int> _dimmed = new(StringComparer.Ordinal);
    /// <summary>What time each deck was last told, and when: a deck counts on by itself.</summary>
    private readonly Dictionary<string, (int Second, long At)> _told = new(StringComparer.Ordinal);
    private bool _systemIsLight;
    private ITimer? _timer;

    /// <summary>Raised, outside the lock, when <see cref="IsLight"/> may answer differently for a deck.</summary>
    public event Action? AppearanceChanged;

    /// <param name="language">"en", "de" or "uk": what the deck's own screens speak.</param>
    /// <param name="now">The local time; a fake in tests.</param>
    public DeckDisplayService(string root, IDeckLinks links, TimeProvider time, ILinkLog log, string? language = null,
        Func<DateTime>? now = null)
    {
        _links = links;
        _time = time;
        _log = log;
        _language = language;
        _now = now ?? (() => time.GetLocalNow().DateTime);
        _file = Path.Combine(root, "deck-settings.json");
        _stored = Load();
        foreach (var (deviceId, settings) in _stored)
        {
            // Without a switch by the user there is nothing to compare; with one, it holds until the next change.
            if (settings.Appearance == DeckAppearance.Schedule)
                _scheduled[deviceId] = settings.SwitchedFrom ?? settings.LightHours.IsLight(Minute);
            if (settings.NightDim is not null) _dimmed[deviceId] = settings.BrightnessAt(Minute);
        }
    }

    private int Minute => (int)_now().TimeOfDay.TotalMinutes;
    private int Second => (int)_now().TimeOfDay.TotalSeconds;

    /// <summary>Whether this computer shows light colours. Set before <see cref="Start"/> and kept current.</summary>
    public bool SystemIsLight
    {
        get { lock (_gate) return _systemIsLight; }
        set
        {
            lock (_gate)
            {
                if (value == _systemIsLight) return;
                _systemIsLight = value;
                if (_timer is null) return;
                AutomaticChanged(_stored.Where(s => s.Value.Appearance == DeckAppearance.System).Select(s => s.Key).ToList(), value);
            }
            AppearanceChanged?.Invoke();
        }
    }

    public void Start()
    {
        lock (_gate)
        {
            if (_timer is not null) return;
            // The computer changed while the app was not running: a switch made before that is over.
            foreach (var (deviceId, settings) in _stored.ToList())
                if (settings.Appearance == DeckAppearance.System && settings.SwitchedFrom == !_systemIsLight)
                    _stored[deviceId] = settings with { SwitchedFrom = null };
            _links.MessageReceived += OnMessage;
            // Looks at the clock instead of sleeping until the next change: that also covers a computer that slept,
            // another time zone and a clock set by hand.
            _timer = _time.CreateTimer(_ => Check(), null, Tick, Tick);
        }
        Check();
    }

    public void Dispose()
    {
        lock (_gate)
        {
            if (_timer is null) return;
            _links.MessageReceived -= OnMessage;
            _timer.Dispose();
            _timer = null;
        }
    }

    /// <summary>What this computer last set, or what the firmware starts with.</summary>
    public DeckDisplaySettings SettingsFor(string deviceId)
    {
        lock (_gate) return _stored.GetValueOrDefault(deviceId) ?? DeckDisplaySettings.FirmwareDefault;
    }

    /// <summary>Whether this computer has the deck show light colours.</summary>
    public bool IsLight(string deviceId)
    {
        lock (_gate) return IsLightLocked(_stored.GetValueOrDefault(deviceId) ?? DeckDisplaySettings.FirmwareDefault);
    }

    public void Set(DeckDisplaySettings settings, string deviceId)
    {
        bool changed;
        lock (_gate) changed = SetLocked(settings, deviceId);
        if (changed) AppearanceChanged?.Invoke();
    }

    /// <summary>Tells the decks whose time has come, and the time again to those whose count is off.</summary>
    public void Check()
    {
        var appearance = false;
        lock (_gate)
        {
            var minute = Minute;
            foreach (var (deviceId, settings) in _stored.ToList())
            {
                if (settings.Appearance != DeckAppearance.Schedule) continue;
                var light = settings.LightHours.IsLight(minute);
                if (_scheduled.TryGetValue(deviceId, out var last) && last == light) continue;
                _scheduled[deviceId] = light;
                AutomaticChanged([deviceId], light);
                appearance = true;
            }
            foreach (var (deviceId, settings) in _stored.ToList())
            {
                if (settings.NightDim is null) continue;
                var brightness = settings.BrightnessAt(minute);
                if (_dimmed.TryGetValue(deviceId, out var last) && last == brightness) continue;
                _dimmed[deviceId] = brightness;
                Send(deviceId);
            }
            // After an hour, or as soon as the deck's count is off: another time zone, summer time, a clock set by hand.
            var second = Second;
            foreach (var (deviceId, last) in _told.ToList())
            {
                var passed = (int)_time.GetElapsedTime(last.At).TotalSeconds;
                var apart = Math.Abs((last.Second + passed - second) % 86400);
                if (passed >= 3600 || Math.Min(apart, 86400 - apart) > 5) SendUpdate(new SettingsUpdate(), deviceId);
            }
        }
        if (appearance) AppearanceChanged?.Invoke();
    }

    private void OnMessage(DeckMessage message)
    {
        var body = message.Envelope;
        if (body.BodyCase == Envelope.BodyOneofCase.LayoutState)
        {
            lock (_gate) Send(message.DeviceId);
            return;
        }
        if (body.BodyCase != Envelope.BodyOneofCase.KeyEvent) return;
        var key = body.KeyEvent;
        if (key.PageId != SidePage || key.Press != PressType.Down || key.KeyId is not ("light" or "dark")) return;
        // The deck has already changed its colours (D-059). With fixed colours the key changes the setting, else it
        // holds until the next automatic change.
        var light = key.KeyId == "light";
        bool changed;
        lock (_gate)
        {
            var settings = _stored.GetValueOrDefault(message.DeviceId) ?? DeckDisplaySettings.FirmwareDefault;
            if (settings.IsAutomatic)
            {
                var automatic = AutomaticIsLight(settings);
                settings = settings with { SwitchedFrom = light == automatic ? null : automatic };
            }
            else settings = settings with { Appearance = light ? DeckAppearance.Light : DeckAppearance.Dark };
            changed = SetLocked(settings, message.DeviceId);
        }
        if (changed) AppearanceChanged?.Invoke();
    }

    /// <returns>Whether the colours changed.</returns>
    private bool SetLocked(DeckDisplaySettings settings, string deviceId)
    {
        if (_stored.GetValueOrDefault(deviceId) == settings) return false;
        var wasLight = IsLightLocked(_stored.GetValueOrDefault(deviceId) ?? DeckDisplaySettings.FirmwareDefault);
        _stored[deviceId] = settings;
        if (settings.Appearance == DeckAppearance.Schedule) _scheduled[deviceId] = AutomaticIsLight(settings);
        else _scheduled.Remove(deviceId);
        if (settings.NightDim is null) _dimmed.Remove(deviceId);
        else _dimmed[deviceId] = settings.BrightnessAt(Minute);
        Save();
        Send(deviceId);
        return IsLightLocked(settings) != wasLight;
    }

    private bool AutomaticIsLight(DeckDisplaySettings settings) =>
        settings.Appearance == DeckAppearance.System ? _systemIsLight : settings.LightHours.IsLight(Minute);

    private bool IsLightLocked(DeckDisplaySettings settings)
    {
        if (!settings.IsAutomatic) return settings.Appearance == DeckAppearance.Light;
        var automatic = AutomaticIsLight(settings);
        return settings.SwitchedFrom == automatic ? !automatic : automatic;
    }

    /// <summary>The user's own switch ends here.</summary>
    private void AutomaticChanged(IReadOnlyList<string> decks, bool light)
    {
        var ended = decks.Where(d => _stored[d].SwitchedFrom is { } from && from != light).ToList();
        foreach (var deviceId in ended) _stored[deviceId] = _stored[deviceId] with { SwitchedFrom = null };
        if (ended.Count > 0) Save();
        foreach (var deviceId in decks) Send(deviceId);
    }

    /// <summary>A deck this computer never set anything on keeps its own values and only learns the app's language.</summary>
    private void Send(string deviceId)
    {
        var update = new SettingsUpdate();
        if (_stored.GetValueOrDefault(deviceId) is { } settings)
        {
            update.Brightness = (uint)settings.BrightnessAt(Minute);
            update.SleepAfterS = (uint)settings.SleepAfterSeconds;
            update.Screensaver = settings.ClockWhenIdle ? "clock" : "off";
            update.Light = IsLightLocked(settings);
        }
        else if (_language is null) return;
        if (_language is not null) update.Language = _language;
        SendUpdate(update, deviceId);
    }

    /// <summary>Every update carries the time.</summary>
    private void SendUpdate(SettingsUpdate update, string deviceId)
    {
        if (_links.Find(deviceId) is not { VersionMismatch: false })
        {
            _told.Remove(deviceId);
            return;
        }
        var second = Second;
        update.ClockS = (uint)second;
        _told[deviceId] = (second, _time.GetTimestamp());
        // Started here, under the lock, so that a link takes the updates in this order.
        _ = _links.SendTrackedAsync(deviceId, new Envelope { SettingsUpdate = update });
    }

    // ---- the file ----

    private sealed record StoredHours(int LightFrom, int DarkFrom);

    private sealed record StoredNight(int Brightness, int From, int To);

    private sealed record StoredDeck(int Brightness, int SleepAfterSeconds, string? Appearance, StoredHours? LightHours,
        bool? SwitchedFrom, StoredNight? NightDim, bool? ClockWhenIdle);

    private sealed record StoredFile(int Format, Dictionary<string, StoredDeck> Decks);

    private Dictionary<string, DeckDisplaySettings> Load()
    {
        var decks = new Dictionary<string, DeckDisplaySettings>(StringComparer.Ordinal);
        try
        {
            if (!File.Exists(_file)) return decks;
            var content = JsonSerializer.Deserialize<StoredFile>(File.ReadAllText(_file), Json);
            if (content is not { Format: Format, Decks: not null }) throw new JsonException("another format");
            foreach (var (deviceId, d) in content.Decks)
            {
                if (!SessionCore.IsWellFormedDeviceId(deviceId) || d is null) continue;
                // A file from another version may name an appearance this one does not know: dark, as the decks were.
                var appearance = d.Appearance switch
                {
                    "light" => DeckAppearance.Light,
                    "system" => DeckAppearance.System,
                    "schedule" => DeckAppearance.Schedule,
                    _ => DeckAppearance.Dark,
                };
                decks[deviceId] = new DeckDisplaySettings(d.Brightness, d.SleepAfterSeconds, appearance,
                    d.LightHours is { } h ? new LightHours(h.LightFrom, h.DarkFrom) : null, d.SwitchedFrom,
                    d.NightDim is { } n ? new NightDim(n.Brightness, n.From, n.To) : null, d.ClockWhenIdle ?? false);
            }
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            _log.Write(LogLevel.Error, $"deck-settings.json cannot be read ({ex.GetType().Name}); the decks keep their own settings");
            decks.Clear();
        }
        return decks;
    }

    private void Save()
    {
        var content = new StoredFile(Format, _stored.OrderBy(s => s.Key, StringComparer.Ordinal).ToDictionary(s => s.Key,
            s => new StoredDeck(s.Value.Brightness, s.Value.SleepAfterSeconds,
                s.Value.Appearance.ToString().ToLowerInvariant(),
                new StoredHours(s.Value.LightHours.LightFrom, s.Value.LightHours.DarkFrom), s.Value.SwitchedFrom,
                s.Value.NightDim is { } n ? new StoredNight(n.Brightness, n.From, n.To) : null, s.Value.ClockWhenIdle)));
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_file)!);
            var temporary = _file + ".tmp";
            File.WriteAllText(temporary, JsonSerializer.Serialize(content, Json));
            File.Move(temporary, _file, overwrite: true);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            _log.Write(LogLevel.Error, $"cannot save deck-settings.json ({ex.GetType().Name})");
        }
    }
}
