using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Forms;
using DeckPult.Core;
using DeckPult.Core.Firmware;
using DeckPult.Core.Actions;
using DeckPult.Core.Bluetooth;
using DeckPult.Core.Display;
using DeckPult.Core.Editor;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Core.Plugins;
using DeckPult.Core.Usb;
using DeckPult.Core.Wifi;
using DeckPult.Windows;
using Microsoft.Win32;

namespace DeckPult.App;

/// <summary>
/// Tray-only app: no main window, a notification-area icon whose menu lists the connected decks. All link work runs
/// off the UI thread (DeckPult.Core); only menu and window updates are marshalled here.
/// </summary>
public partial class App : System.Windows.Application
{
    private const string InstanceName = @"Local\DeckPult";
    private const string OpenSettingsName = @"Local\DeckPult.Settings";
    private Mutex? _instance;
    private EventWaitHandle? _openSettings;
    private RegisteredWaitHandle? _openSettingsWait;
    private SettingsWindow? _settings;
    private GuideWindow? _guide;
    private FirmwareUpdater? _firmware;
    private BoardFlasher? _flasher;
    private BoardWindow? _boardWindow;
    private WebDeckWindow? _webDeckWindow;
    private bool _hasWebDeck;
    private bool _restart;
    private NotifyIcon? _tray;
    private ContextMenuStrip? _menu;
    private Strings _strings = null!;
    private FileLinkLog? _log;
    private DeckRegistry? _registry;
    private WindowsSerialPorts? _serialPorts;
    private UsbLinkManager? _usb;
    private WindowsBluetooth? _bluetoothDevices;
    private BluetoothLinkManager? _bluetooth;
    private DnsSdAdvertiser? _advertiser;
    private WifiHost? _wifi;
    private WifiSetup? _wifiSetup;
    private LayoutSync? _layouts;
    private EditorWindow? _editor;
    private ActionEngine? _actions;
    private DeckDisplayService? _display;
    private WeatherService? _weather;
    private WindowsActions? _windowsActions;
    private ForegroundAppWatcher? _foreground;
    private PluginHub? _plugins;
    private DeckQuestions? _questions;
    private PluginHostProcess? _pluginHost;
    /// <summary>When a waiting request came into the menu while it was open; 0 if it was there when it opened.</summary>
    private readonly Dictionary<string, long> _requestShownAt = new(StringComparer.Ordinal);
    private string _dataDirectory = "";
    private string _version = "0.0.0";
    private readonly Dictionary<string, WifiSetupWindow> _setupWindows = new(StringComparer.Ordinal);

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        // One copy only: two would share the decks' ports. Starting it again opens the running one's settings.
        _openSettings = new EventWaitHandle(false, EventResetMode.AutoReset, OpenSettingsName);
        _instance = new Mutex(initiallyOwned: true, InstanceName, out var first);
        if (!first)
        {
            _openSettings.Set();
            _instance.Dispose();
            _instance = null;
            Shutdown();
            return;
        }
        _dataDirectory = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "DeckPult");
        _strings = Strings.System(AppPreferences.Load(_dataDirectory).Language);

        _menu = new ContextMenuStrip();
        _tray = new NotifyIcon
        {
            // Placeholder until the project has its own icon.
            // The program's own icon, which the build puts into the exe.
            Icon = (Environment.ProcessPath is { } exe ? System.Drawing.Icon.ExtractAssociatedIcon(exe) : null) ?? SystemIcons.Application,
            Text = _strings["app.name"],
            ContextMenuStrip = _menu,
            Visible = true,
        };
        _tray.DoubleClick += (_, _) => OpenSettings();
        RebuildMenu();
        StartLinks();
        _openSettingsWait = ThreadPool.RegisterWaitForSingleObject(_openSettings,
            (_, _) => Dispatcher.InvokeAsync(OpenSettings), null, Timeout.Infinite, executeOnlyOnce: false);
    }

    private void StartLinks()
    {
        var dataDirectory = _dataDirectory;
        var time = TimeProvider.System;
        _log = new FileLinkLog(Path.Combine(dataDirectory, "logs", "deckpult.log"), time);
        var version = typeof(App).Assembly.GetName().Version?.ToString(3) ?? "0.0.0";
        _version = version;
        var host = new HostIdentity(HostIdFile.LoadOrCreate(Path.Combine(dataDirectory, "host-id")), Environment.MachineName, version);
        _log.Write(LogLevel.Info, $"DeckPult {version} starting");

        _registry = new DeckRegistry(_log);
        _registry.Changed += () => Dispatcher.InvokeAsync(RebuildMenu);
        var keys = new FileLinkKeyStore(Path.Combine(dataDirectory, "link-keys.json"), new DpapiProtector(), _log);

        // Layouts and icons live in the roaming data folder (docs/EDITOR.md, "App side"). Started before any link, so
        // no LayoutState is missed.
        var layoutDirectory = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "DeckPult");
        try
        {
            _layouts = new LayoutSync(_registry, new LayoutStore(layoutDirectory, _log), keys, time, _log)
            {
                DefaultNameFormat = _strings["shell.deck.default_name"],
            };
            _layouts.DevicesChanged += () => Dispatcher.InvokeAsync(RebuildMenu);
            _layouts.Start();
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            // Without its data folder the app still links decks; it only cannot edit layouts.
            _log.Write(LogLevel.Error, $"layouts disabled: data folder not usable ({ex.GetType().Name})");
            _layouts = null;
        }

        StartActions(dataDirectory);

        // Screen settings are this computer's: they include its clock and colours. Before any link, as the others.
        _display = new DeckDisplayService(dataDirectory, _registry, time, _log, _strings.Language)
        {
            SystemIsLight = WindowsTheme.IsLight(),
        };
        _display.Start();
        SystemEvents.UserPreferenceChanged += OnPreferenceChanged;
        SystemEvents.TimeChanged += OnTimeChanged;
        _weather = new WeatherService(dataDirectory, _registry, _strings.Language, _strings.Get, time, _log);
        _weather.Start();
        _firmware = new FirmwareUpdater(_registry, new FirmwareLibrary(Path.Combine(AppContext.BaseDirectory, "firmware")), time, _log);
        // Progress comes in many small steps: the window and the menu are redrawn on the UI thread.
        _firmware.Changed += () => Dispatcher.InvokeAsync(() =>
        {
            RebuildMenu();
            _settings?.OnChanged();
        });

        _serialPorts = new WindowsSerialPorts(_log);
        _usb = new UsbLinkManager(_serialPorts, _registry, host, time, _log);
        _usb.DeviceLog += (port, line) => _log.Write(LogLevel.Debug, $"deck log {port}: {line}");
        _usb.Start();
        StartBoardFlasher();

        StartBluetooth(host, time);

        _advertiser = new DnsSdAdvertiser(_log);
        var webDeck = WebDeckFiles.Load(Path.Combine(AppContext.BaseDirectory, "webdeck"));
        _hasWebDeck = webDeck is not null;
        _wifi = new WifiHost(keys, _registry, host, _advertiser, LocalAddress.ChooseForThisComputer,
            new WifiServerOptions { WebDeck = webDeck }, time, _log);
        _wifi.Start();
        _wifiSetup = new WifiSetup(_registry, keys, _wifi, host, LocalAddress.ChooseForThisComputer, _log);

        SystemEvents.PowerModeChanged += OnPowerModeChanged;
        // After start-up, so the tray icon is there first.
        Dispatcher.InvokeAsync(OpenFirstRunGuide, System.Windows.Threading.DispatcherPriority.ApplicationIdle);
    }

    /// <summary>
    /// What keys do on this computer: open an application or link, run an approved command, switch pages. Stored in the
    /// local data folder, not the roaming one: an approval is for this computer only (D-034). Started before any link.
    /// </summary>
    private void StartActions(string dataDirectory)
    {
        try
        {
            _windowsActions = new WindowsActions(_log!);
            _plugins = new PluginHub(_registry!, new PluginSettings(Path.Combine(dataDirectory, "plugin-settings.json"),
                new DpapiProtector("DeckPult plugin settings v1"), _log!), _strings.Language, _log!);
            _plugins.RequestsChanged += () => Dispatcher.InvokeAsync(RebuildMenu);
            _actions = new ActionEngine(new HostActionStore(dataDirectory), _registry!, _windowsActions, plugins: _plugins)
            {
                MutedText = _strings["shell.tile.muted"],
            };
            _actions.Start();
            var hub = _plugins;
            var engine = _actions;
            var apps = _windowsActions;
            _questions = new DeckQuestions(_registry!, new(_strings["shell.question.title"], _strings["shell.question.back"],
                    _strings["shell.question.next"], _strings["shell.question.open_app"]),
                engine.QuestionPages, agent => OpenAgent(apps, agent));
            var questions = _questions;
            hub.QuestionsChanged += () => questions.Set(hub.Questions);
            hub.OpenQuestion += questions.Open;
            StartPlugins(_plugins);
            var actions = _actions;
            // The watcher calls on this (UI) thread; the engine only looks up a rule and queues a message.
            _foreground = new ForegroundAppWatcher(_log!, (program, name) => actions.HandleActiveAppChanged(program, name));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            _log!.Write(LogLevel.Error, $"host actions disabled: data folder not usable ({ex.GetType().Name})");
            _actions = null;
        }
    }

    /// <summary>Plugins are optional: without them the decks still work, and the editor says what is missing.</summary>
    /// <summary>Opens the app of an agent by its Start menu name; a running one comes to the front.</summary>
    private async void OpenAgent(WindowsActions apps, string agent)
    {
        var name = agent == "codex" ? "ChatGPT" : agent == "antigravity" ? "Antigravity" : "Claude";
        try
        {
            await apps.OpenAppAsync(name);
        }
        catch (Exception ex)
        {
            _log?.Write(LogLevel.Error, $"the app of {agent} was not opened ({ex.GetType().Name})");
        }
    }

    private void StartPlugins(PluginHub hub)
    {
        try
        {
            hub.Start();
        }
        catch (System.Net.Sockets.SocketException ex)
        {
            _log!.Write(LogLevel.Error, $"plugin server cannot start ({ex.SocketErrorCode})");
            return;
        }
        var host = new PluginHostProcess(new PluginHostProcess.Options(PluginHostProcess.FindNode(), PluginHostProcess.FindScript()), _log!);
        hub.HostProblem = () => host.Problem;
        host.Start(hub.Port, hub.Token);
        _pluginHost = host;
    }

    /// <summary>Bluetooth is optional: missing, off or failing, USB and Wi-Fi carry on without it.</summary>
    private void StartBluetooth(HostIdentity host, TimeProvider time)
    {
        try
        {
            StartBluetoothCore(host, time);
        }
        catch (Exception ex)
        {
            // E.g. the WinRT projection cannot load on this system. The JIT fails inside StartBluetoothCore, so this
            // catch sees it.
            _log?.Write(LogLevel.Warning, $"bluetooth disabled ({ex.GetType().Name})");
            var manager = _bluetooth;
            _bluetooth = null;
            if (manager is not null) _ = manager.DisposeAsync().AsTask();
            try
            {
                _bluetoothDevices?.Dispose();
            }
            catch (Exception)
            {
                // Nothing more to release.
            }
            _bluetoothDevices = null;
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private void StartBluetoothCore(HostIdentity host, TimeProvider time)
    {
        _bluetoothDevices = new WindowsBluetooth(_log!);
        _bluetooth = new BluetoothLinkManager(_bluetoothDevices, _registry!, host, time, _log!);
        _bluetooth.Start();
        _bluetoothDevices.Start();
    }

    private void OnPowerModeChanged(object sender, PowerModeChangedEventArgs e)
    {
        // Raised on a SystemEvents thread; nothing here touches the UI.
        if (e.Mode == PowerModes.Suspend)
        {
            if (_usb is not null) _ = _usb.SuspendAsync();
            if (_bluetooth is not null) _ = _bluetooth.SuspendAsync();
        }
        else if (e.Mode == PowerModes.Resume)
        {
            _usb?.Resume();
            _weather?.SystemDidWake();
            _bluetooth?.Resume();
        }
    }

    private void OnPreferenceChanged(object sender, UserPreferenceChangedEventArgs e)
    {
        if (e.Category == UserPreferenceCategory.General && _display is not null) _display.SystemIsLight = WindowsTheme.IsLight();
    }

    private void OnTimeChanged(object? sender, EventArgs e)
    {
        TimeZoneInfo.ClearCachedData();
        _display?.Check();
    }

    private void RebuildMenu()
    {
        if (_menu is null) return;
        _menu.Items.Clear();
        _menu.Items.Add(new ToolStripLabel(_strings["app.name"]) { Font = new Font(_menu.Font, System.Drawing.FontStyle.Bold) });

        AddRequests(_menu);

        if (_layouts is not null) _menu.Items.Add(_strings["shell.editor.open"], null, (_, _) => OpenEditor(null));

        var decks = _registry?.Decks ?? Array.Empty<DeckSnapshot>();
        if (decks.Count == 0) _menu.Items.Add(new ToolStripLabel(_strings["menu.no_device"]));
        foreach (var deck in decks)
        {
            var name = _layouts?.NameOf(deck.DeviceId) ?? DeckNames.Default(deck.DeviceId, _strings["shell.deck.default_name"]);
            var item = new ToolStripMenuItem(_strings.Get("device.linked", new Dictionary<string, string>
            {
                ["name"] = name,
                ["link"] = _strings[deck.ActiveLink.StringKey()],
            }));
            var setup = new ToolStripMenuItem(_strings["wifi.menu"]) { Enabled = WifiSetup.CanSetUp(deck) };
            var deviceId = deck.DeviceId;
            if (_layouts is not null)
            {
                var edit = new ToolStripMenuItem(_strings["shell.editor.edit_deck"]);
                edit.Click += (_, _) => OpenEditor(deviceId);
                item.DropDownItems.Add(edit);
            }
            setup.Click += (_, _) => OpenWifiSetup(deviceId, name);
            item.DropDownItems.Add(setup);
            var screen = new ToolStripMenuItem(_strings["menu.screen"]) { Enabled = DeckScreen.CanSet(deck) };
            screen.DropDownItems.Add(_strings["menu.screen.off"], null, (_, _) => _ = DeckScreen.SetAsync(_registry!, deviceId, on: false));
            screen.DropDownItems.Add(_strings["menu.screen.wake"], null, (_, _) => _ = DeckScreen.SetAsync(_registry!, deviceId, on: true));
            item.DropDownItems.Add(screen);
            AddDeckControls(item, deck);
            _menu.Items.Add(item);
            if (deck.VersionMismatch)
                _menu.Items.Add(new ToolStripLabel(_strings.Get("device.update_needed", new Dictionary<string, string> { ["name"] = name })));
        }

        _menu.Items.Add(new ToolStripSeparator());
        if (_layouts is not null) _menu.Items.Add(_strings["editor.home.button"], null, (_, _) => OpenSmartHome());
        if (_hasWebDeck) _menu.Items.Add(_strings["webdeck.menu"], null, (_, _) => OpenWebDeck(null));
        if (_flasher is not null) _menu.Items.Add(_strings["board.menu"], null, (_, _) => OpenBoardSetup());
        _menu.Items.Add(_strings["weather.menu"], null, (_, _) => OpenSettings(weather: true));
        _menu.Items.Add(_strings["settings.menu"], null, (_, _) => OpenSettings());
        _menu.Items.Add(_strings["menu.quit"], null, (_, _) => Shutdown());
    }

    /// <summary>Brightness, pages by app and "show page", as the deck's card in the Mac app's panel.</summary>
    private void AddDeckControls(ToolStripMenuItem item, DeckSnapshot deck)
    {
        var deviceId = deck.DeviceId;
        if (_hasWebDeck && deck.Hello.BoardId == WebDeckInvitation.BoardId)
            item.DropDownItems.Add(_strings["webdeck.show_code"], null, (_, _) => OpenWebDeck(deviceId));
        if (_firmware is { } firmware)
        {
            var state = firmware.StateOf(deviceId);
            if (state?.IsRunning == true)
                item.DropDownItems.Add(new ToolStripLabel(FirmwareText.Of(_strings!, state)));
            else if (firmware.OfferFor(deviceId) is not null)
                item.DropDownItems.Add(_strings!["firmware.menu"], null, (_, _) => OpenSettings());
        }
        if (_display is { } display && !deck.VersionMismatch)
        {
            var brightness = new ToolStripMenuItem(_strings["settings.decks.brightness"]);
            brightness.DropDownOpening += (_, _) =>
            {
                var now = display.SettingsFor(deviceId).Brightness;
                foreach (ToolStripMenuItem level in brightness.DropDownItems) level.Checked = (int)level.Tag! == now;
            };
            foreach (var percent in new[] { 10, 25, 50, 75, 100 })
            {
                var level = new ToolStripMenuItem($"{percent} %") { Tag = percent };
                level.Click += (_, _) => display.Set(display.SettingsFor(deviceId).WithBrightness(percent), deviceId);
                brightness.DropDownItems.Add(level);
            }
            item.DropDownItems.Add(brightness);
        }
        if (_actions is not { } actions) return;
        var follow = new ToolStripMenuItem(_strings["menu.follow_apps"]) { Checked = actions.GetConfig(deviceId).AutoSwitchEnabled };
        follow.Click += (_, _) =>
        {
            try
            {
                actions.SetFollowsApps(deviceId, !follow.Checked);
                follow.Checked = !follow.Checked;
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                _log?.Write(LogLevel.Warning, "cannot save whether pages follow apps");
            }
        };
        item.DropDownItems.Add(follow);
        if (_layouts is not { } layouts || deck.VersionMismatch) return;
        var show = new ToolStripMenuItem(_strings["menu.show_page"]);
        // Filled when opened: the layout is read off the UI thread. The placeholder gives the item its arrow.
        show.DropDownItems.Add(new ToolStripMenuItem("…") { Enabled = false });
        show.DropDownOpening += async (_, _) =>
        {
            try
            {
                var (layout, _) = await layouts.GetLayoutAsync(deviceId);
                if (layout is null) return;
                show.DropDownItems.Clear();
                foreach (var page in layout.Pages)
                {
                    var pageId = page.PageId;
                    show.DropDownItems.Add(Verbatim(page.Name.Length > 0 ? page.Name : pageId), null,
                        (_, _) => _ = actions.ShowPageAsync(deviceId, pageId));
                }
            }
            catch (BridgeException)
            {
                // No layout for this deck.
            }
        };
        item.DropDownItems.Add(show);
    }

    /// <summary>What plugins wait on the user for (a Claude Code tool call), with Approve and Deny.</summary>
    private void AddRequests(ContextMenuStrip menu)
    {
        var requests = _plugins?.Requests ?? Array.Empty<PluginRequest>();
        foreach (var gone in _requestShownAt.Keys.Except(requests.Select(RequestKey)).ToList()) _requestShownAt.Remove(gone);
        foreach (var request in requests)
        {
            _requestShownAt.TryAdd(RequestKey(request), menu.Visible ? Environment.TickCount64 : 0);
            var title = request.Source.Length > 0 ? $"{request.Title} · {request.Source}" : request.Title;
            if (request.Count > 1)
            {
                title += " · " + _strings.Get("menu.request.position", new Dictionary<string, string>
                {
                    ["position"] = request.Position.ToString(System.Globalization.CultureInfo.InvariantCulture),
                    ["count"] = request.Count.ToString(System.Globalization.CultureInfo.InvariantCulture),
                });
            }
            menu.Items.Add(new ToolStripSeparator());
            menu.Items.Add(new ToolStripLabel(Verbatim(title)) { Font = new Font(menu.Font, System.Drawing.FontStyle.Bold) });
            foreach (var line in MenuLines(request.Detail)) menu.Items.Add(new ToolStripLabel(Verbatim(line)));
            menu.Items.Add(_strings["menu.request.approve"], null, (_, _) => Answer(request, allow: true));
            menu.Items.Add(_strings["menu.request.deny"], null, (_, _) => Answer(request, allow: false));
        }
        if (requests.Count > 0) menu.Items.Add(new ToolStripSeparator());
    }

    /// <summary>A menu takes "&amp;" as the mark of a shortcut letter and would show "a &amp;&amp; b" as "a &amp; b".</summary>
    private static string Verbatim(string text) => text.Replace("&", "&&");

    private static string RequestKey(PluginRequest request) => $"{request.PluginId}/{request.RequestId}";

    private void Answer(PluginRequest request, bool allow)
    {
        // It took another one's place under the pointer: nobody has read it yet. It stays in the menu.
        if (_requestShownAt.TryGetValue(RequestKey(request), out var at) && at != 0 && Environment.TickCount64 - at < 1000) return;
        _plugins?.Answer(request, allow);
    }

    /// <summary>All of the text, as a command must be readable to the end before it is approved: lines of up to 80 characters.</summary>
    private static IEnumerable<string> MenuLines(string text)
    {
        foreach (var line in text.Split(new[] { '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries))
            for (var i = 0; i < line.Length; i += 80) yield return line.Substring(i, Math.Min(80, line.Length - i));
    }

    /// <summary>One editor window; the menu opens it, with the chosen deck selected.</summary>
    private void OpenEditor(string? deviceId)
    {
        if (_layouts is null || _log is null) return;
        if (_editor is null)
        {
            var info = new AppInfo("windows", _version, _strings.Language);
            _editor = new EditorWindow(_strings, _layouts, info, Path.Combine(_dataDirectory, "WebView2"), _log, _actions,
                _windowsActions is { } windowsActions ? windowsActions.ListApps : null, _plugins, _display, _registry?.Tiles);
            _editor.Closed += (_, _) => _editor = null;
        }
        _editor.ShowFor(deviceId);
    }

    /// <summary>The setup guide. Once it was shown it does not open by itself again.</summary>
    private void OpenGuide()
    {
        if (_registry is null || _strings is null) return;
        if (_guide is null)
        {
            _guide = new GuideWindow(_strings, _registry,
                id => _layouts?.NameOf(id) ?? DeckNames.Default(id, _strings["shell.deck.default_name"]),
                id =>
                {
                    OpenEditor(id);
                    _editor?.OpenPresets();
                },
                OpenEditor,
                _flasher is null ? null : OpenBoardSetup);
            _guide.Closed += (_, _) => _guide = null;
        }
        _guide.Show();
        _guide.Activate();
    }

    private void OpenFirstRunGuide()
    {
        if (_dataDirectory is not { } root) return;
        var preferences = AppPreferences.Load(root);
        if (preferences.GuideShown) return;
        try
        {
            (preferences with { GuideShown = true }).Save(root);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            _log?.Write(LogLevel.Warning, "cannot save that the guide was shown");
        }
        OpenGuide();
    }

    /// <summary>Only with images and esptool next to the app (or PlatformIO's esptool for a development build).</summary>
    private void StartBoardFlasher()
    {
        var images = new BoardImages(Path.Combine(AppContext.BaseDirectory, "boards"));
        if (images.Boards.Count == 0 || BoardFlasher.FindEsptool(AppContext.BaseDirectory) is not { } esptool || _usb is not { } usb) return;
        _flasher = new BoardFlasher(images, BoardFlasher.Program(esptool), async hold =>
        {
            if (!hold) usb.Release();
            else
            {
                await usb.HoldAsync();
                // The app's own channel may still be closing the port.
                await Task.Delay(300);
            }
        }, id => _layouts?.Knows(id) == true);
    }

    private void OpenBoardSetup()
    {
        if (_flasher is null || _registry is null || _usb is not { } usb) return;
        if (_boardWindow is null)
        {
            _boardWindow = new BoardWindow(_strings, _flasher, _registry, usb.BoardPorts,
                id => _layouts?.NameOf(id) ?? DeckNames.Default(id, _strings["shell.deck.default_name"]), OpenEditor);
            _boardWindow.Closed += (_, _) => _boardWindow = null;
        }
        _boardWindow.Show();
        _boardWindow.Activate();
    }

    private void OpenWebDeck(string? existing)
    {
        if (_wifi is not { } wifi || _registry is null) return;
        _webDeckWindow?.Close();
        _webDeckWindow = new WebDeckWindow(_strings, wifi, _registry, LocalAddress.ChooseForThisComputer, OpenEditor, existing);
        _webDeckWindow.Closed += (sender, _) =>
        {
            if (ReferenceEquals(sender, _webDeckWindow)) _webDeckWindow = null;
        };
        _webDeckWindow.Show();
        _webDeckWindow.Activate();
    }

    private void OpenSmartHome()
    {
        OpenEditor(null);
        _editor?.OpenSmartHome();
    }

    private void OpenSettings() => OpenSettings(weather: false);

    private void OpenSettings(bool weather)
    {
        if (_registry is null || _display is null || _weather is null) return;
        if (_settings is null)
        {
            _settings = new SettingsWindow(new SettingsContext(_strings, _dataDirectory, _version, _registry, _layouts,
                _display, _actions, Restart, _weather, _plugins,
                OpenEditor, OpenSmartHome, OpenGuide, _firmware));
            _settings.Closed += (_, _) => _settings = null;
        }
        if (weather) _settings.ShowWeather();
        _settings.Show();
        if (_settings.WindowState == WindowState.Minimized) _settings.WindowState = WindowState.Normal;
        _settings.Activate();
    }

    private void Restart()
    {
        _restart = true;
        Shutdown();
    }

    private void OpenWifiSetup(string deviceId, string name)
    {
        if (_wifiSetup is null || _registry is null) return;
        if (_setupWindows.TryGetValue(deviceId, out var open))
        {
            open.Activate();
            return;
        }
        var window = new WifiSetupWindow(_strings, _wifiSetup, _registry, deviceId, name);
        window.Closed += (_, _) => _setupWindows.Remove(deviceId);
        _setupWindows[deviceId] = window;
        window.Show();
        window.Activate();
    }

    protected override void OnExit(ExitEventArgs e)
    {
        SystemEvents.PowerModeChanged -= OnPowerModeChanged;
        SystemEvents.UserPreferenceChanged -= OnPreferenceChanged;
        SystemEvents.TimeChanged -= OnTimeChanged;
        _display?.Dispose();
        _weather?.Dispose();
        _firmware?.Dispose();
        _foreground?.Dispose();
        _actions?.Dispose();
        _tray?.Dispose(); // removes the icon from the tray immediately
        // Close links cleanly, but never hang the exit on a stuck driver.
        var shutdown = Task.Run(async () =>
        {
            var pluginHost = _pluginHost?.DisposeAsync().AsTask() ?? Task.CompletedTask;
            if (_usb is not null) await _usb.DisposeAsync();
            if (_bluetooth is not null) await _bluetooth.DisposeAsync(); // unsubscribes and releases every GATT object
            if (_wifi is not null) await _wifi.DisposeAsync();
            if (_layouts is not null) await _layouts.DisposeAsync();
            await pluginHost; // its plugins may still save settings, so the hub goes last
            _questions?.Dispose();
            if (_plugins is not null) await _plugins.DisposeAsync();
        });
        try
        {
            shutdown.Wait(TimeSpan.FromSeconds(3));
        }
        catch (AggregateException)
        {
            // Exiting anyway.
        }
        _advertiser?.Dispose();
        _serialPorts?.Dispose();
        _bluetoothDevices?.Dispose();
        _openSettingsWait?.Unregister(null);
        _openSettings?.Dispose();
        _log?.Write(LogLevel.Info, "DeckPult stopped");
        // Released first, so that the new copy is not taken for a second one.
        _instance?.Dispose();
        if (_restart && Environment.ProcessPath is { } executable) Process.Start(executable)?.Dispose();
        base.OnExit(e);
    }
}
