using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Forms;
using DeckPult.Core;
using DeckPult.Core.Actions;
using DeckPult.Core.Bluetooth;
using DeckPult.Core.Editor;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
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
    private WindowsActions? _windowsActions;
    private ForegroundAppWatcher? _foreground;
    private string _dataDirectory = "";
    private string _version = "0.0.0";
    private readonly Dictionary<string, WifiSetupWindow> _setupWindows = new(StringComparer.Ordinal);

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        _strings = Strings.System();

        _menu = new ContextMenuStrip();
        _tray = new NotifyIcon
        {
            // Placeholder until the project has its own icon.
            Icon = SystemIcons.Application,
            Text = _strings["app.name"],
            ContextMenuStrip = _menu,
            Visible = true,
        };
        RebuildMenu();
        StartLinks();
    }

    private void StartLinks()
    {
        var dataDirectory = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "DeckPult");
        _dataDirectory = dataDirectory;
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

        _serialPorts = new WindowsSerialPorts(_log);
        _usb = new UsbLinkManager(_serialPorts, _registry, host, time, _log);
        _usb.DeviceLog += (port, line) => _log.Write(LogLevel.Debug, $"deck log {port}: {line}");
        _usb.Start();

        StartBluetooth(host, time);

        _advertiser = new DnsSdAdvertiser(_log);
        _wifi = new WifiHost(keys, _registry, host, _advertiser, LocalAddress.ChooseForThisComputer, new WifiServerOptions(), time, _log);
        _wifi.Start();
        _wifiSetup = new WifiSetup(_registry, keys, _wifi, host, LocalAddress.ChooseForThisComputer, _log);

        SystemEvents.PowerModeChanged += OnPowerModeChanged;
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
            _actions = new ActionEngine(new HostActionStore(dataDirectory), _registry!, _windowsActions)
            {
                MutedText = _strings["shell.tile.muted"],
            };
            _actions.Start();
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
            _bluetooth?.Resume();
        }
    }

    private void RebuildMenu()
    {
        if (_menu is null) return;
        _menu.Items.Clear();
        _menu.Items.Add(new ToolStripLabel(_strings["app.name"]) { Font = new Font(_menu.Font, System.Drawing.FontStyle.Bold) });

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
            _menu.Items.Add(item);
            if (deck.VersionMismatch)
                _menu.Items.Add(new ToolStripLabel(_strings.Get("device.update_needed", new Dictionary<string, string> { ["name"] = name })));
        }

        _menu.Items.Add(new ToolStripSeparator());
        _menu.Items.Add(_strings["menu.quit"], null, (_, _) => Shutdown());
    }

    /// <summary>One editor window; the menu opens it, with the chosen deck selected.</summary>
    private void OpenEditor(string? deviceId)
    {
        if (_layouts is null || _log is null) return;
        if (_editor is null)
        {
            var info = new AppInfo("windows", _version, _strings.Language);
            _editor = new EditorWindow(_strings, _layouts, info, Path.Combine(_dataDirectory, "WebView2"), _log, _actions,
                _windowsActions is { } windowsActions ? windowsActions.ListApps : null);
            _editor.Closed += (_, _) => _editor = null;
        }
        _editor.ShowFor(deviceId);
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
        _foreground?.Dispose();
        _actions?.Dispose();
        _tray?.Dispose(); // removes the icon from the tray immediately
        // Close links cleanly, but never hang the exit on a stuck driver.
        var shutdown = Task.Run(async () =>
        {
            if (_usb is not null) await _usb.DisposeAsync();
            if (_bluetooth is not null) await _bluetooth.DisposeAsync(); // unsubscribes and releases every GATT object
            if (_wifi is not null) await _wifi.DisposeAsync();
            if (_layouts is not null) await _layouts.DisposeAsync();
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
        _log?.Write(LogLevel.Info, "DeckPult stopped");
        base.OnExit(e);
    }
}
