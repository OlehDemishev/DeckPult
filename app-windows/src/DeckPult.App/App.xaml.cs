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
using DeckPult.Core.Bluetooth;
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
        var time = TimeProvider.System;
        _log = new FileLinkLog(Path.Combine(dataDirectory, "logs", "deckpult.log"), time);
        var version = typeof(App).Assembly.GetName().Version?.ToString(3) ?? "0.0.0";
        var host = new HostIdentity(HostIdFile.LoadOrCreate(Path.Combine(dataDirectory, "host-id")), Environment.MachineName, version);
        _log.Write(LogLevel.Info, $"DeckPult {version} starting");

        _registry = new DeckRegistry(_log);
        _registry.Changed += () => Dispatcher.InvokeAsync(RebuildMenu);

        _serialPorts = new WindowsSerialPorts(_log);
        _usb = new UsbLinkManager(_serialPorts, _registry, host, time, _log);
        _usb.DeviceLog += (port, line) => _log.Write(LogLevel.Debug, $"deck log {port}: {line}");
        _usb.Start();

        StartBluetooth(host, time);

        var keys = new FileLinkKeyStore(Path.Combine(dataDirectory, "link-keys.json"), new DpapiProtector(), _log);
        _advertiser = new DnsSdAdvertiser(_log);
        _wifi = new WifiHost(keys, _registry, host, _advertiser, LocalAddress.ChooseForThisComputer, new WifiServerOptions(), time, _log);
        _wifi.Start();
        _wifiSetup = new WifiSetup(_registry, keys, _wifi, host, LocalAddress.ChooseForThisComputer, _log);

        SystemEvents.PowerModeChanged += OnPowerModeChanged;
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

        var decks = _registry?.Decks ?? Array.Empty<DeckSnapshot>();
        if (decks.Count == 0) _menu.Items.Add(new ToolStripLabel(_strings["menu.no_device"]));
        foreach (var deck in decks)
        {
            var name = DeckNames.Display(deck, decks);
            var item = new ToolStripMenuItem(_strings.Get("device.linked", new Dictionary<string, string>
            {
                ["name"] = name,
                ["link"] = _strings[deck.ActiveLink.StringKey()],
            }));
            var setup = new ToolStripMenuItem(_strings["wifi.menu"]) { Enabled = WifiSetup.CanSetUp(deck) };
            var deviceId = deck.DeviceId;
            setup.Click += (_, _) => OpenWifiSetup(deviceId, name);
            item.DropDownItems.Add(setup);
            _menu.Items.Add(item);
            if (deck.VersionMismatch)
                _menu.Items.Add(new ToolStripLabel(_strings.Get("device.update_needed", new Dictionary<string, string> { ["name"] = name })));
        }

        _menu.Items.Add(new ToolStripSeparator());
        _menu.Items.Add(_strings["menu.quit"], null, (_, _) => Shutdown());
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
        _tray?.Dispose(); // removes the icon from the tray immediately
        // Close links cleanly, but never hang the exit on a stuck driver.
        var shutdown = Task.Run(async () =>
        {
            if (_usb is not null) await _usb.DisposeAsync();
            if (_bluetooth is not null) await _bluetooth.DisposeAsync(); // unsubscribes and releases every GATT object
            if (_wifi is not null) await _wifi.DisposeAsync();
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
