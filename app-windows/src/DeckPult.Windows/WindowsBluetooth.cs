using System.Globalization;
using System.Runtime.InteropServices;
using DeckPult.Core.Bluetooth;
using DeckPult.Core.Link;
using Windows.Devices.Bluetooth;
using Windows.Devices.Bluetooth.GenericAttributeProfile;
using Windows.Devices.Enumeration;
using Windows.Devices.Radios;

namespace DeckPult.Windows;

/// <summary>
/// Paired decks with the DeckPult data service, through WinRT (LINK.md, "Bluetooth", "Finding the deck").
/// </summary>
/// <remarks>
/// <para>The app never scans for advertisements and never pairs: a <see cref="DeviceWatcher"/> over the GATT service
/// device interfaces of <see cref="BluetoothUuids.Service"/> (<see cref="GattDeviceService.GetDeviceSelectorFromUuid"/>)
/// lists only devices the user paired in Windows Settings that offer the service. For each one the app holds a
/// <see cref="BluetoothLEDevice"/> to follow <c>ConnectionStatusChanged</c>; holding it does not connect
/// (https://learn.microsoft.com/windows/apps/develop/devices-sensors/gatt-client, "Connect to the device").</para>
/// <para>The system's HID driver keeps its own use of the connection. The app opens only its own service, shared, and
/// never touches the HID service, so the keyboard keeps working; when the app lets go, Windows disconnects only if no
/// one else uses the device, and the HID driver does.</para>
/// <para>Everything here fails soft: no adapter, radio off, Bluetooth service stopped or an API missing makes
/// <see cref="GetDevices"/> empty or throw <see cref="BluetoothUnavailableException"/>, never more.</para>
/// </remarks>
public sealed class WindowsBluetooth : IBluetoothProvider, IDisposable
{
    /// <summary>DEVPKEY_DeviceInterface_Bluetooth_DeviceAddress of a GATT service interface.</summary>
    private const string DeviceAddressProperty = "System.DeviceInterface.Bluetooth.DeviceAddress";

    private readonly ILinkLog _log;
    private readonly object _gate = new();
    private readonly Dictionary<string, Tracked> _interfaces = new(StringComparer.OrdinalIgnoreCase);
    private DeviceWatcher? _watcher;
    private Radio? _radio;
    private bool _unavailable;
    private bool _disposed;

    public WindowsBluetooth(ILinkLog log) => _log = log;

    public event Action? DevicesChanged;

    /// <summary>Starts watching. Never throws: without Bluetooth the provider just reports no devices.</summary>
    public void Start()
    {
        _ = Task.Run(WatchRadioAsync);
        StartWatcher();
    }

    private void StartWatcher()
    {
        lock (_gate)
        {
            if (_disposed) return;
            try
            {
                if (_watcher is { } old)
                {
                    Unhook(old);
                    if (old.Status is DeviceWatcherStatus.Started or DeviceWatcherStatus.EnumerationCompleted) old.Stop();
                    // The new watcher reports every deck again; objects from before a Bluetooth service restart are stale.
                    foreach (var stale in _interfaces.Values) stale.Release(this);
                    _interfaces.Clear();
                }
                var watcher = DeviceInformation.CreateWatcher(
                    GattDeviceService.GetDeviceSelectorFromUuid(BluetoothUuids.Service),
                    [DeviceAddressProperty],
                    DeviceInformationKind.DeviceInterface);
                watcher.Added += OnAdded;
                watcher.Updated += OnUpdated;
                watcher.Removed += OnRemoved;
                watcher.Stopped += OnStopped;
                _watcher = watcher;
                watcher.Start();
                _unavailable = false;
            }
            catch (Exception ex) when (IsWinRtFailure(ex))
            {
                _watcher = null;
                if (!_unavailable) _log.Write(LogLevel.Info, $"bluetooth: cannot watch paired devices ({Describe(ex)})");
                _unavailable = true;
            }
        }
    }

    private void Unhook(DeviceWatcher watcher)
    {
        watcher.Added -= OnAdded;
        watcher.Updated -= OnUpdated;
        watcher.Removed -= OnRemoved;
        watcher.Stopped -= OnStopped;
    }

    private async Task WatchRadioAsync()
    {
        try
        {
            var adapter = await BluetoothAdapter.GetDefaultAsync();
            if (adapter is null)
            {
                _log.Write(LogLevel.Info, "bluetooth: no adapter");
                return;
            }
            if (!adapter.IsLowEnergySupported) _log.Write(LogLevel.Info, "bluetooth: adapter without Bluetooth LE");
            var radio = await adapter.GetRadioAsync();
            lock (_gate)
            {
                if (_disposed) return;
                _radio = radio;
                radio.StateChanged += OnRadioStateChanged;
            }
        }
        catch (Exception ex) when (IsWinRtFailure(ex))
        {
            // Without radio notifications the connection events still tell when decks go away.
            _log.Write(LogLevel.Debug, $"bluetooth: radio state not available ({Describe(ex)})");
        }
    }

    private void OnRadioStateChanged(Radio sender, object args)
    {
        _log.Write(LogLevel.Info, $"bluetooth: radio {sender.State}");
        RaiseChanged();
    }

    private bool RadioOff
    {
        get
        {
            try
            {
                return _radio is { } radio && radio.State != RadioState.On;
            }
            catch (Exception ex) when (IsWinRtFailure(ex))
            {
                return false;
            }
        }
    }

    public IReadOnlyList<BluetoothDeviceInfo> GetDevices()
    {
        bool restart;
        lock (_gate)
        {
            if (_disposed) return [];
            // The watcher stops for good if the Bluetooth service restarts; start it again.
            restart = _watcher is null || _watcher.Status is DeviceWatcherStatus.Aborted or DeviceWatcherStatus.Stopped;
        }
        if (restart) StartWatcher();
        RetryUnresolved();
        lock (_gate)
        {
            if (_unavailable) throw new BluetoothUnavailableException("Bluetooth device enumeration is not available");
            var radioOff = RadioOff;
            var result = new List<BluetoothDeviceInfo>();
            foreach (var tracked in _interfaces.Values)
            {
                if (tracked.Device is not { } device) continue;
                bool connected;
                string id;
                string name;
                try
                {
                    id = device.DeviceId;
                    name = device.Name;
                    connected = !radioOff && device.ConnectionStatus == BluetoothConnectionStatus.Connected;
                }
                catch (Exception ex) when (IsWinRtFailure(ex))
                {
                    continue;
                }
                if (result.Any(r => r.Id == id)) continue; // a device may list the service twice
                result.Add(new BluetoothDeviceInfo(id, string.IsNullOrEmpty(name) ? id : name, connected));
            }
            return result;
        }
    }

    public async Task<IBluetoothConnection> OpenAsync(string deviceId, IBluetoothReceiver receiver, CancellationToken cancellationToken)
    {
        lock (_gate)
            if (_disposed) throw new ObjectDisposedException(nameof(WindowsBluetooth));
        return await GattDataConnection.OpenAsync(deviceId, receiver, _log, cancellationToken).ConfigureAwait(false);
    }

    private void OnAdded(DeviceWatcher sender, DeviceInformation info)
    {
        var tracked = new Tracked(info.Id, info) { Resolving = true };
        lock (_gate)
        {
            if (_disposed || _interfaces.ContainsKey(info.Id)) return;
            _interfaces[info.Id] = tracked;
        }
        _ = Task.Run(() => ResolveAsync(tracked));
    }

    /// <summary>A deck whose device could not be found (radio off, system busy) is looked up again on the next scan.</summary>
    private void RetryUnresolved()
    {
        List<Tracked> unresolved;
        lock (_gate)
        {
            unresolved = _interfaces.Values.Where(t => t.Device is null && !t.Resolving).ToList();
            foreach (var tracked in unresolved) tracked.Resolving = true;
        }
        foreach (var tracked in unresolved) _ = Task.Run(() => ResolveAsync(tracked));
    }

    private void OnUpdated(DeviceWatcher sender, DeviceInformationUpdate update) => RaiseChanged();

    private void OnRemoved(DeviceWatcher sender, DeviceInformationUpdate update)
    {
        Tracked? removed;
        lock (_gate)
        {
            if (!_interfaces.Remove(update.Id, out removed)) return;
        }
        removed.Release(this);
        RaiseChanged();
    }

    private void OnStopped(DeviceWatcher sender, object args)
    {
        // Aborted (Bluetooth service restarted, adapter removed): GetDevices restarts it on the next scan.
        if (sender.Status == DeviceWatcherStatus.Aborted) _log.Write(LogLevel.Info, "bluetooth: device watcher aborted");
        RaiseChanged();
    }

    /// <summary>Finds the Bluetooth LE device behind a service interface and follows its connection.</summary>
    private async Task ResolveAsync(Tracked tracked)
    {
        var info = tracked.Info;
        BluetoothLEDevice? device = null;
        try
        {
            if (ParseAddress(info.Properties.TryGetValue(DeviceAddressProperty, out var raw) ? raw : null) is { } address)
            {
                device = await BluetoothLEDevice.FromBluetoothAddressAsync(address);
            }
            else
            {
                // Fallback: the service object knows its device. Opened shared and released at once.
                using var service = await GattDeviceService.FromIdAsync(info.Id, GattSharingMode.SharedReadAndWrite);
                if (service?.Session?.DeviceId is { } bluetoothId) device = await BluetoothLEDevice.FromIdAsync(bluetoothId.Id);
            }
        }
        catch (Exception ex) when (IsWinRtFailure(ex))
        {
            if (!tracked.FailureLogged) _log.Write(LogLevel.Info, $"bluetooth: paired deck not resolved ({Describe(ex)})");
            tracked.FailureLogged = true;
        }
        lock (_gate)
        {
            tracked.Resolving = false;
            if (device is null) return;
            if (_disposed || !_interfaces.TryGetValue(tracked.InterfaceId, out var current) || current != tracked)
            {
                device.Dispose();
                return;
            }
            tracked.Device = device;
            device.ConnectionStatusChanged += OnConnectionStatusChanged;
            device.GattServicesChanged += OnGattServicesChanged;
        }
        _log.Write(LogLevel.Debug, $"bluetooth: paired deck {device.Name} ({device.ConnectionStatus})");
        RaiseChanged();
    }

    private void OnConnectionStatusChanged(BluetoothLEDevice sender, object args) => RaiseChanged();

    private void OnGattServicesChanged(BluetoothLEDevice sender, object args) => RaiseChanged();

    /// <summary>The property is a string of 12 hex digits on current Windows; other forms are accepted too.</summary>
    internal static ulong? ParseAddress(object? raw)
    {
        switch (raw)
        {
            case ulong value when value != 0:
                return value;
            case string text:
                var hex = text.Replace(":", "", StringComparison.Ordinal).Replace("-", "", StringComparison.Ordinal).Trim();
                return hex.Length is > 0 and <= 12
                       && ulong.TryParse(hex, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out var parsed) && parsed != 0
                    ? parsed
                    : null;
            default:
                return null;
        }
    }

    private void RaiseChanged()
    {
        try
        {
            DevicesChanged?.Invoke();
        }
        catch (Exception ex)
        {
            _log.Write(LogLevel.Error, $"bluetooth: change handler threw {ex.GetType().Name}");
        }
    }

    internal static bool IsWinRtFailure(Exception ex) =>
        ex is COMException or IOException or UnauthorizedAccessException or InvalidOperationException
            or ArgumentException or NotSupportedException or PlatformNotSupportedException or TypeLoadException
            or EntryPointNotFoundException or FileNotFoundException;

    /// <summary>Exception type and HRESULT for the log; WinRT messages may contain device names, nothing secret.</summary>
    internal static string Describe(Exception ex) => $"{ex.GetType().Name} 0x{ex.HResult:X8}";

    public void Dispose()
    {
        List<Tracked> tracked;
        DeviceWatcher? watcher;
        Radio? radio;
        lock (_gate)
        {
            if (_disposed) return;
            _disposed = true;
            tracked = _interfaces.Values.ToList();
            _interfaces.Clear();
            watcher = _watcher;
            _watcher = null;
            radio = _radio;
            _radio = null;
        }
        try
        {
            if (radio is not null) radio.StateChanged -= OnRadioStateChanged;
            if (watcher is not null)
            {
                Unhook(watcher);
                if (watcher.Status is DeviceWatcherStatus.Started or DeviceWatcherStatus.EnumerationCompleted) watcher.Stop();
            }
        }
        catch (Exception ex) when (IsWinRtFailure(ex))
        {
        }
        foreach (var t in tracked) t.Release(this);
    }

    private sealed class Tracked(string interfaceId, DeviceInformation info)
    {
        public string InterfaceId { get; } = interfaceId;
        public DeviceInformation Info { get; } = info;
        public BluetoothLEDevice? Device;
        public bool Resolving; // under _gate
        public bool FailureLogged;

        public void Release(WindowsBluetooth owner)
        {
            var device = Interlocked.Exchange(ref Device, null);
            if (device is null) return;
            try
            {
                device.ConnectionStatusChanged -= owner.OnConnectionStatusChanged;
                device.GattServicesChanged -= owner.OnGattServicesChanged;
                // Releases the app's reference only; the HID driver keeps the connection.
                device.Dispose();
            }
            catch (Exception ex) when (IsWinRtFailure(ex))
            {
            }
        }
    }
}
