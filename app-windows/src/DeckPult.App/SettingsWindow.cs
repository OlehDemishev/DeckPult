using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using DeckPult.Core;
using DeckPult.Core.Firmware;
using DeckPult.Core.Actions;
using DeckPult.Core.Display;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Core.Plugins;
using DeckPult.Windows;

namespace DeckPult.App;

/// <summary>What the Settings window works with.</summary>
internal sealed record SettingsContext(
    Strings Strings,
    string DataFolder,
    string Version,
    DeckRegistry Registry,
    LayoutSync? Layouts,
    DeckDisplayService Display,
    ActionEngine? Actions,
    Action Restart,
    WeatherService Weather,
    PluginHub? Plugins,
    Action<string?> OpenEditor,
    Action OpenSmartHome,
    Action OpenGuide,
    FirmwareUpdater? Firmware);

/// <summary>The Mac app's Settings: General and Decks. Built in code; all text comes from i18n/.</summary>
internal sealed class SettingsWindow : Window
{
    private readonly SettingsContext _context;
    private readonly StackPanel _decks = new() { Margin = new Thickness(16) };
    private string _chosen = "";
    /// <summary>While controls are filled with what is stored, their change events mean nothing.</summary>
    private bool _building;
    private readonly StackPanel _pages = new() { Margin = new Thickness(16) };
    private readonly StackPanel _extensions = new() { Margin = new Thickness(16) };
    private readonly StackPanel _commands = new() { Margin = new Thickness(16) };
    private readonly TabItem _weather;

    public void ShowWeather() => _weather.IsSelected = true;

    public SettingsWindow(SettingsContext context)
    {
        _context = context;
        Title = T("settings.title");
        Width = 480;
        Height = 560;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;

        var tabs = new TabControl();
        tabs.Items.Add(new TabItem { Header = T("settings.general"), Content = Scroll(General()) });
        tabs.Items.Add(new TabItem { Header = T("settings.decks"), Content = Scroll(_decks) });
        _weather = new TabItem { Header = T("settings.weather"), Content = Scroll(Weather()) };
        tabs.Items.Add(_weather);
        tabs.Items.Add(new TabItem { Header = T("settings.pages_by_app"), Content = Scroll(_pages) });
        tabs.Items.Add(new TabItem { Header = T("settings.plugins"), Content = Scroll(_extensions) });
        tabs.Items.Add(new TabItem { Header = T("settings.commands"), Content = Scroll(_commands) });
        // These lists change elsewhere (the editor, the menu): they are read again when their tab is opened.
        tabs.SelectionChanged += (_, e) =>
        {
            if (ReferenceEquals(e.OriginalSource, tabs)) OnChanged();
        };
        Content = tabs;

        if (context.Layouts is not null) context.Layouts.DevicesChanged += OnChanged;
        context.Registry.Changed += OnChanged;
        context.Display.AppearanceChanged += OnChanged;
        Closed += (_, _) =>
        {
            if (context.Layouts is not null) context.Layouts.DevicesChanged -= OnChanged;
            context.Registry.Changed -= OnChanged;
            context.Display.AppearanceChanged -= OnChanged;
        };
        OnChanged();
    }

    private string T(string key) => _context.Strings[key];

    private string T(string key, string name, string value) =>
        _context.Strings.Get(key, new Dictionary<string, string> { [name] = value });

    private static ScrollViewer Scroll(UIElement content) =>
        new() { Content = content, VerticalScrollBarVisibility = ScrollBarVisibility.Auto };

    // ---- General ----

    private StackPanel General()
    {
        var panel = new StackPanel { Margin = new Thickness(16) };
        var executable = Environment.ProcessPath ?? "";

        var login = new CheckBox { Content = T("settings.general.open_at_login"), IsChecked = LoginItem.IsEnabled(executable) };
        var loginFailed = Note(T("settings.general.open_at_login.failed_windows"));
        loginFailed.Visibility = Visibility.Collapsed;
        login.Click += (_, _) =>
        {
            var wanted = login.IsChecked == true;
            var ok = LoginItem.Set(executable, wanted);
            loginFailed.Visibility = ok ? Visibility.Collapsed : Visibility.Visible;
            if (!ok) login.IsChecked = !wanted;
        };
        panel.Children.Add(login);
        panel.Children.Add(loginFailed);

        var preferences = AppPreferences.Load(_context.DataFolder);
        var choices = new List<(string Code, string Name)> { ("", T("settings.general.language.system_windows")) };
        // Each language under its own name.
        choices.AddRange(AppPreferences.Languages.Select(code => (code, Capitalised(CultureInfo.GetCultureInfo(code).NativeName))));
        var language = Choice(choices.Select(c => c.Name), Math.Max(0, choices.FindIndex(c => c.Code == preferences.Language)));
        var restart = new StackPanel { Visibility = Visibility.Collapsed };
        restart.Children.Add(Note(T("settings.general.language.restart_needed")));
        restart.Children.Add(Button(T("settings.general.restart"), _context.Restart));
        language.SelectionChanged += (_, _) =>
        {
            if (language.SelectedIndex < 0) return;
            var code = choices[language.SelectedIndex].Code;
            if (!TrySave(() => (AppPreferences.Load(_context.DataFolder) with { Language = code }).Save(_context.DataFolder))) return;
            restart.Visibility = code == preferences.Language ? Visibility.Collapsed : Visibility.Visible;
        };
        panel.Children.Add(Row(T("settings.general.language"), language));
        panel.Children.Add(restart);

        panel.Children.Add(Row(T("settings.general.version"), new TextBlock { Text = _context.Version }));
        var result = Note("");
        var open = new Button { Content = T("settings.general.open_release"), Visibility = Visibility.Collapsed };
        Uri? page = null;
        open.Click += (_, _) => { if (page is not null) Open(page.ToString()); };
        var check = new Button { Content = T("settings.general.check"), HorizontalAlignment = HorizontalAlignment.Left, Padding = new Thickness(10, 3, 10, 3) };
        check.Click += async (_, _) =>
        {
            check.IsEnabled = false;
            var answer = await UpdateCheck.CheckAsync(_context.Version);
            check.IsEnabled = true;
            page = answer.Page;
            open.Visibility = page is null ? Visibility.Collapsed : Visibility.Visible;
            result.Text = answer.State switch
            {
                UpdateState.Available => T("settings.general.available", "version", answer.Version),
                UpdateState.UpToDate => T("settings.general.up_to_date", "version", answer.Version),
                UpdateState.NoRelease => T("settings.general.no_release"),
                _ => T("settings.general.check_failed"),
            };
        };
        panel.Children.Add(check);
        panel.Children.Add(result);
        panel.Children.Add(open);
        panel.Children.Add(Note(T("settings.general.updates.explain")));
        panel.Children.Add(Button(T("guide.title"), _context.OpenGuide));
        panel.Children.Add(Button(T("settings.general.show_data_windows"), () => Open(_context.DataFolder)));
        return panel;
    }

    // ---- Weather ----

    private StackPanel Weather()
    {
        var service = _context.Weather;
        var panel = new StackPanel { Margin = new Thickness(16) };
        panel.Children.Add(Note(T("weather.explain")));
        var current = new TextBlock { Margin = new Thickness(0, 0, 0, 8) };
        var name = new TextBox();
        var problem = Note("");
        var places = new StackPanel();
        var turnOff = new Button { Content = T("weather.turn_off"), HorizontalAlignment = HorizontalAlignment.Left, Padding = new Thickness(10, 3, 10, 3) };
        static string Called(WeatherCity city) => city.Region.Length == 0 ? city.Name : $"{city.Name}, {city.Region}";
        void Show()
        {
            current.Text = service.City is { } city ? T("weather.current_city", "city", Called(city)) : "";
            turnOff.Visibility = service.City is null ? Visibility.Collapsed : Visibility.Visible;
        }
        void Choose(WeatherCity? city)
        {
            if (!TrySave(() => service.SetCity(city))) return;
            places.Children.Clear();
            name.Text = "";
            Show();
        }
        var search = new Button { Content = T("weather.search"), Padding = new Thickness(10, 3, 10, 3), Margin = new Thickness(8, 0, 0, 0) };
        async void Search()
        {
            var query = name.Text.Trim();
            if (query.Length == 0 || !search.IsEnabled) return;
            search.IsEnabled = false;
            problem.Text = "";
            places.Children.Clear();
            try
            {
                var found = await service.SearchAsync(query);
                if (found.Count == 0) problem.Text = T("weather.not_found");
                foreach (var place in found) places.Children.Add(Button(Called(place), () => Choose(place)));
            }
            catch (Exception)
            {
                problem.Text = T("weather.no_answer");
            }
            search.IsEnabled = true;
        }
        search.Click += (_, _) => Search();
        name.KeyDown += (_, e) => { if (e.Key == Key.Enter) Search(); };
        turnOff.Click += (_, _) => Choose(null);
        var row = new DockPanel();
        DockPanel.SetDock(search, Dock.Right);
        row.Children.Add(search);
        row.Children.Add(name);
        panel.Children.Add(current);
        panel.Children.Add(new TextBlock { Text = T("weather.city"), Margin = new Thickness(0, 0, 0, 4) });
        panel.Children.Add(row);
        panel.Children.Add(problem);
        panel.Children.Add(places);
        panel.Children.Add(Note(T("weather.source")));
        panel.Children.Add(turnOff);
        Show();
        return panel;
    }

    // ---- Decks ----

    internal void OnChanged() => Dispatcher.InvokeAsync(ShowDecksAsync);

    private async Task ShowDecksAsync()
    {
        // Not under the user's hands: the next change, or leaving the field, shows it.
        if (_decks.IsKeyboardFocusWithin && Keyboard.FocusedElement is TextBox) return;
        var decks = await KnownDecksAsync();
        _building = true;
        _decks.Children.Clear();
        if (decks.Count == 0)
        {
            _decks.Children.Add(Note(T("settings.decks.none_windows")));
        }
        else
        {
            var index = Math.Max(0, decks.FindIndex(d => d.Id == _chosen));
            _chosen = decks[index].Id;
            var picker = Choice(decks.Select(d => d.Name), index);
            picker.SelectionChanged += (_, _) =>
            {
                if (_building || picker.SelectedIndex < 0) return;
                _chosen = decks[picker.SelectedIndex].Id;
                OnChanged();
            };
            _decks.Children.Add(Row(T("settings.decks.deck"), picker));
            ShowDeck(decks[index]);
        }
        _building = false;
        ShowPages(decks);
        ShowPlugins();
        ShowCommands(decks);
    }

    // ---- Pages by app, plugins, approved commands ----

    private void ShowPages(List<(string Id, string Name, DeckSnapshot? Link)> decks)
    {
        _pages.Children.Clear();
        if (_context.Actions is not { } actions || decks.Count == 0)
        {
            _pages.Children.Add(Note(T("settings.decks.none_windows")));
            return;
        }
        var index = Math.Max(0, decks.FindIndex(d => d.Id == _chosen));
        var id = decks[index].Id;
        var picker = Choice(decks.Select(d => d.Name), index);
        picker.SelectionChanged += (_, _) =>
        {
            if (picker.SelectedIndex < 0) return;
            _chosen = decks[picker.SelectedIndex].Id;
            OnChanged();
        };
        _pages.Children.Add(Row(T("settings.decks.deck"), picker));
        var config = actions.GetConfig(id);
        var follow = new CheckBox { Content = T("settings.pages.follow"), IsChecked = config.AutoSwitchEnabled };
        follow.Click += (_, _) =>
        {
            TrySave(() => actions.SetFollowsApps(id, follow.IsChecked == true));
            OnChanged();
        };
        _pages.Children.Add(follow);
        _pages.Children.Add(new TextBlock { Text = T("settings.pages.rules"), FontWeight = FontWeights.Bold, Margin = new Thickness(0, 14, 0, 4) });
        if (config.AppRules.Count == 0) _pages.Children.Add(Note(T("settings.pages.no_rules")));
        foreach (var rule in config.AppRules)
        {
            var app = rule.AppName.Length > 0 ? rule.AppName : rule.App;
            var enabled = new CheckBox
            {
                Content = _context.Strings.Get("settings.pages.rule", new Dictionary<string, string> { ["app"] = app, ["page"] = rule.PageId }),
                IsChecked = rule.Enabled, VerticalAlignment = VerticalAlignment.Center,
            };
            enabled.Click += (_, _) =>
            {
                TrySave(() => actions.ChangeRule(id, rule.Id, enabled.IsChecked == true));
                OnChanged();
            };
            var remove = Button(T("settings.pages.remove"), () =>
            {
                TrySave(() => actions.ChangeRule(id, rule.Id, null));
                OnChanged();
            });
            var line = new DockPanel();
            DockPanel.SetDock(remove, Dock.Right);
            line.Children.Add(remove);
            line.Children.Add(enabled);
            _pages.Children.Add(line);
        }
        _pages.Children.Add(Button(T("settings.pages.edit"), () => _context.OpenEditor(id)));
    }

    private void ShowPlugins()
    {
        _extensions.Children.Clear();
        var names = (_context.Plugins?.Manifests() ?? []).Select(m => (string?)m?["name"]).OfType<string>().ToList();
        if (_context.Plugins?.HostProblem?.Invoke() is { } problem) _extensions.Children.Add(Note(T("settings.plugins.problem." + problem)));
        else if (names.Count == 0) _extensions.Children.Add(Note(T("settings.plugins.starting")));
        // First-party plugins name an i18n key; a third-party one its own text.
        foreach (var name in names) _extensions.Children.Add(new TextBlock { Text = T(name), Margin = new Thickness(0, 2, 0, 2) });
        _extensions.Children.Add(Note(T("settings.plugins.explain")));
        _extensions.Children.Add(Button(T("editor.home.open"), _context.OpenSmartHome));
        _extensions.Children.Add(Button(T("settings.plugins.open"), () => _context.OpenEditor(null)));
    }

    private void ShowCommands(List<(string Id, string Name, DeckSnapshot? Link)> decks)
    {
        _commands.Children.Clear();
        if (_context.Actions is not { } actions) return;
        var (shown, others) = actions.ApprovedCommands(decks.Select(d => (d.Id, d.Name)));
        if (shown.Count == 0 && others == 0) _commands.Children.Add(Note(T("settings.commands.none")));
        foreach (var command in shown)
        {
            var text = new StackPanel();
            text.Children.Add(new TextBlock { Text = command.Command, TextWrapping = TextWrapping.Wrap });
            text.Children.Add(Note(command.Place));
            var revoke = Button(T("settings.commands.revoke"), () =>
            {
                TrySave(() => actions.RevokeHash(command.Hash));
                OnChanged();
            });
            revoke.VerticalAlignment = VerticalAlignment.Top;
            var line = new DockPanel();
            DockPanel.SetDock(revoke, Dock.Right);
            line.Children.Add(revoke);
            line.Children.Add(text);
            _commands.Children.Add(line);
        }
        if (others > 0) _commands.Children.Add(Note(T("settings.commands.others", "n", others.ToString(CultureInfo.CurrentCulture))));
        _commands.Children.Add(Note(T("settings.commands.explain_windows")));
    }

    private async Task<List<(string Id, string Name, DeckSnapshot? Link)>> KnownDecksAsync()
    {
        if (_context.Layouts is { } layouts)
        {
            try
            {
                return (await layouts.ListDevicesAsync()).Select(d => (d.DeviceId, d.Name, _context.Registry.Find(d.DeviceId))).ToList();
            }
            catch (BridgeException)
            {
                // Shutting down.
            }
        }
        return _context.Registry.Decks
            .Select(d => (d.DeviceId, DeckNames.Default(d.DeviceId, T("shell.deck.default_name")), (DeckSnapshot?)d)).ToList();
    }

    private void ShowDeck((string Id, string Name, DeckSnapshot? Link) deck)
    {
        var id = deck.Id;
        var settings = _context.Display.SettingsFor(id);

        if (_context.Layouts is { } layouts)
        {
            var name = new TextBox { Text = deck.Name, MaxLength = 40 };
            async void Rename()
            {
                var wanted = name.Text.Trim();
                if (wanted == deck.Name) return;
                try
                {
                    await layouts.RenameAsync(id, wanted);
                }
                catch (BridgeException)
                {
                    Say(T("settings.not_saved"));
                }
                OnChanged();
            }
            name.LostKeyboardFocus += (_, _) => Rename();
            name.KeyDown += (_, e) => { if (e.Key == Key.Enter) Rename(); };
            _decks.Children.Add(Row(T("settings.decks.name"), name));
        }
        var status = deck.Link is { } link
            ? T("settings.decks.connected", "link", T(link.ActiveLink.StringKey()))
            : T("settings.decks.away");
        _decks.Children.Add(Row(T("settings.decks.status"), new TextBlock { Text = status }));
        if (deck.Link is null) _decks.Children.Add(Note(T("settings.decks.sent_later")));

        var brightness = Level(settings.Brightness, value => Change(id, s => s.WithBrightness(value)));
        _decks.Children.Add(Row(T("settings.decks.brightness"), brightness));

        var sleeps = DeckDisplaySettings.SleepChoices.Contains(settings.SleepAfterSeconds)
            ? DeckDisplaySettings.SleepChoices.ToList()
            : DeckDisplaySettings.SleepChoices.Append(settings.SleepAfterSeconds).Order().ToList();
        var sleep = Choice(sleeps.Select(SleepName), sleeps.IndexOf(settings.SleepAfterSeconds));
        sleep.SelectionChanged += (_, _) => Change(id, s => new DeckDisplaySettings(s.Brightness,
            sleeps[Math.Max(0, sleep.SelectedIndex)], s.Appearance, s.LightHours, s.SwitchedFrom, s.NightDim, s.ClockWhenIdle), redraw: true);
        _decks.Children.Add(Row(T("settings.decks.sleep"), sleep));
        if (settings.SleepAfterSeconds > 0)
        {
            var clock = new CheckBox { Content = T("settings.decks.sleep.clock"), IsChecked = settings.ClockWhenIdle };
            clock.Click += (_, _) => Change(id, s => s with { ClockWhenIdle = clock.IsChecked == true });
            _decks.Children.Add(clock);
        }

        Heading(T("settings.decks.appearance"));
        var appearances = new[] { DeckAppearance.Dark, DeckAppearance.Light, DeckAppearance.System, DeckAppearance.Schedule };
        var appearance = Choice(new[]
        {
            T("settings.decks.appearance.dark"), T("settings.decks.appearance.light"),
            T("settings.decks.appearance.system_windows"), T("settings.decks.appearance.schedule"),
        }, Array.IndexOf(appearances, settings.Appearance));
        appearance.SelectionChanged += (_, _) => Change(id,
            s => s with { Appearance = appearances[Math.Max(0, appearance.SelectedIndex)], SwitchedFrom = null }, redraw: true);
        _decks.Children.Add(Row(T("settings.decks.appearance.colors"), appearance));
        if (settings.Appearance == DeckAppearance.Schedule)
        {
            _decks.Children.Add(Row(T("settings.decks.appearance.light_from"), Time(settings.LightHours.LightFrom,
                minute => Change(id, s => s with { LightHours = new LightHours(minute, s.LightHours.DarkFrom) }))));
            _decks.Children.Add(Row(T("settings.decks.appearance.dark_from"), Time(settings.LightHours.DarkFrom,
                minute => Change(id, s => s with { LightHours = new LightHours(s.LightHours.LightFrom, minute) }))));
        }
        if (settings.SwitchedFrom is not null) _decks.Children.Add(Note(T("settings.decks.appearance.switched")));

        var night = new CheckBox { Content = T("settings.decks.night"), IsChecked = settings.NightDim is not null, Margin = new Thickness(0, 8, 0, 4) };
        night.Click += (_, _) => Change(id, s => s with { NightDim = night.IsChecked == true ? NightDim.Standard : null }, redraw: true);
        _decks.Children.Add(night);
        if (settings.NightDim is { } dim)
        {
            _decks.Children.Add(Row(T("settings.decks.night.from"), Time(dim.From,
                minute => Change(id, s => s with { NightDim = new NightDim(s.NightDim!.Brightness, minute, s.NightDim.To) }))));
            _decks.Children.Add(Row(T("settings.decks.night.to"), Time(dim.To,
                minute => Change(id, s => s with { NightDim = new NightDim(s.NightDim!.Brightness, s.NightDim.From, minute) }))));
            _decks.Children.Add(Row(T("settings.decks.night.brightness"), Level(dim.Brightness,
                value => Change(id, s => s with { NightDim = new NightDim(value, s.NightDim!.From, s.NightDim.To) }))));
        }

        Heading(T("settings.decks.screen"));
        var canSet = DeckScreen.CanSet(deck.Link);
        var screen = new StackPanel { Orientation = Orientation.Horizontal };
        var off = Button(T("settings.decks.screen_off"), () => _ = DeckScreen.SetAsync(_context.Registry, id, on: false));
        var wake = Button(T("menu.screen.wake"), () => _ = DeckScreen.SetAsync(_context.Registry, id, on: true));
        off.IsEnabled = wake.IsEnabled = canSet;
        wake.Margin = new Thickness(8, off.Margin.Top, 0, off.Margin.Bottom);
        screen.Children.Add(off);
        screen.Children.Add(wake);
        _decks.Children.Add(screen);

        if (_context.Actions is { } actions)
        {
            var follow = new CheckBox { Content = T("menu.follow_apps"), IsChecked = actions.GetConfig(id).AutoSwitchEnabled };
            follow.Click += (_, _) =>
            {
                if (!TrySave(() => actions.SetFollowsApps(id, follow.IsChecked == true))) follow.IsChecked = !follow.IsChecked;
            };
            _decks.Children.Add(follow);
        }

        if (_context.Firmware is { } firmware && deck.Link is { } linked)
        {
            Heading(T("firmware.title"));
            var version = linked.Hello.FirmwareVersion;
            _decks.Children.Add(Row(T("firmware.installed"), new TextBlock { Text = version.Length > 0 ? version : "—" }));
            var state = firmware.StateOf(id);
            if (state is not null) _decks.Children.Add(Note(FirmwareText.Of(_context.Strings, state)));
            if (state?.IsRunning != true && firmware.OfferFor(id) is { } offer)
            {
                var update = Button(_context.Strings.Get("firmware.update", new Dictionary<string, string> { ["version"] = offer.Version }),
                    () => firmware.Update(id));
                update.IsEnabled = !offer.NeedsUsb;
                _decks.Children.Add(update);
                _decks.Children.Add(Note(T(offer.NeedsUsb ? "firmware.needs_usb" : "firmware.explain")));
            }
        }
    }

    private void Change(string deviceId, Func<DeckDisplaySettings, DeckDisplaySettings> change, bool redraw = false)
    {
        if (_building) return;
        _context.Display.Set(change(_context.Display.SettingsFor(deviceId)), deviceId);
        if (redraw) OnChanged();
    }

    private string SleepName(int seconds) => seconds switch
    {
        0 => T("settings.decks.sleep.never"),
        >= 3600 when seconds % 3600 == 0 => T("settings.decks.sleep.hours", "n", (seconds / 3600).ToString(CultureInfo.CurrentCulture)),
        _ => T("settings.decks.sleep.minutes", "n", (seconds / 60).ToString(CultureInfo.CurrentCulture)),
    };

    // ---- controls ----

    private static DockPanel Row(string label, FrameworkElement control)
    {
        var row = new DockPanel { Margin = new Thickness(0, 4, 0, 4) };
        var text = new TextBlock { Text = label, Width = 150, TextWrapping = TextWrapping.Wrap, VerticalAlignment = VerticalAlignment.Center };
        DockPanel.SetDock(text, Dock.Left);
        row.Children.Add(text);
        control.VerticalAlignment = VerticalAlignment.Center;
        row.Children.Add(control);
        return row;
    }

    private static TextBlock Note(string text) =>
        new() { Text = text, TextWrapping = TextWrapping.Wrap, Opacity = 0.7, Margin = new Thickness(0, 2, 0, 8) };

    private void Heading(string text) =>
        _decks.Children.Add(new TextBlock { Text = text, FontWeight = FontWeights.Bold, Margin = new Thickness(0, 14, 0, 4) });

    private static Button Button(string text, Action click)
    {
        var button = new Button { Content = text, HorizontalAlignment = HorizontalAlignment.Left, Padding = new Thickness(10, 3, 10, 3), Margin = new Thickness(0, 6, 0, 6) };
        button.Click += (_, _) => click();
        return button;
    }

    private static ComboBox Choice(IEnumerable<string> names, int selected)
    {
        var box = new ComboBox();
        foreach (var name in names) box.Items.Add(name);
        box.SelectedIndex = selected;
        return box;
    }

    private static Slider Level(int value, Action<int> changed)
    {
        var slider = new Slider
        {
            Minimum = 5, Maximum = 100, Value = value, TickFrequency = 5, IsSnapToTickEnabled = true,
            AutoToolTipPlacement = System.Windows.Controls.Primitives.AutoToolTipPlacement.TopLeft,
        };
        // Taken when let go: the deck writes its settings to flash on every change.
        var dragging = false;
        void Take() => changed((int)Math.Round(slider.Value));
        slider.AddHandler(System.Windows.Controls.Primitives.Thumb.DragStartedEvent,
            new System.Windows.Controls.Primitives.DragStartedEventHandler((_, _) => dragging = true));
        slider.AddHandler(System.Windows.Controls.Primitives.Thumb.DragCompletedEvent,
            new System.Windows.Controls.Primitives.DragCompletedEventHandler((_, _) =>
            {
                dragging = false;
                Take();
            }));
        slider.ValueChanged += (_, _) =>
        {
            if (!dragging) Take();
        };
        return slider;
    }

    /// <summary>A time of day as the user's Windows writes it; taken when the field is left or on Enter.</summary>
    private static TextBox Time(int minute, Action<int> changed)
    {
        static string Text(int m) => new TimeOnly(m / 60, m % 60).ToString("t", CultureInfo.CurrentCulture);
        var box = new TextBox { Text = Text(minute), Width = 80, HorizontalAlignment = HorizontalAlignment.Left };
        var current = minute;
        void Take()
        {
            if (TimeOnly.TryParse(box.Text, CultureInfo.CurrentCulture, out var time))
            {
                var wanted = time.Hour * 60 + time.Minute;
                if (wanted != current)
                {
                    current = wanted;
                    changed(wanted);
                }
            }
            box.Text = Text(current);
        }
        box.LostKeyboardFocus += (_, _) => Take();
        box.KeyDown += (_, e) => { if (e.Key == Key.Enter) Take(); };
        return box;
    }

    private static string Capitalised(string name) =>
        name.Length == 0 ? name : char.ToUpper(name[0], CultureInfo.CurrentCulture) + name[1..];

    private bool TrySave(Action save)
    {
        try
        {
            save();
            return true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Say(T("settings.not_saved"));
            return false;
        }
    }

    private void Say(string text) => MessageBox.Show(this, text, Title);

    private static void Open(string target)
    {
        try
        {
            Process.Start(new ProcessStartInfo(target) { UseShellExecute = true })?.Dispose();
        }
        catch (System.ComponentModel.Win32Exception)
        {
            // Nothing opens it.
        }
    }
}

/// <summary>What to say about a firmware update, in Settings and in the tray menu.</summary>
internal static class FirmwareText
{
    public static string Of(Strings strings, FirmwareProgress state) => strings.Get(state.TextKey, new Dictionary<string, string>
    {
        ["percent"] = ((int)(state.Part * 100)).ToString(CultureInfo.CurrentCulture),
        ["version"] = state.Version,
    });
}
