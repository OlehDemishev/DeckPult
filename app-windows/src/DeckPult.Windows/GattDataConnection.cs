using System.Runtime.InteropServices.WindowsRuntime;
using DeckPult.Core.Bluetooth;
using DeckPult.Core.Link;
using Windows.Devices.Bluetooth;
using Windows.Devices.Bluetooth.GenericAttributeProfile;

namespace DeckPult.Windows;

/// <summary>
/// The app's own use of one deck's data service (LINK.md, "Bluetooth"): the service opened in shared mode, RX and TX
/// found with <see cref="BluetoothCacheMode.Uncached"/>, TX subscribed through its CCCD, RX written without response.
/// </summary>
/// <remarks>
/// <para><b>Uncached discovery.</b> Windows keeps a system-wide cache of the deck's attributes that is invalidated only
/// when the deck indicates a service change or is unpaired
/// (https://learn.microsoft.com/uwp/api/windows.devices.bluetooth.bluetoothcachemode). After a firmware update the
/// handles may have moved; cached handles would then write into the wrong attribute. Opening is rare (at most every
/// 30 s per deck), so the app always asks the deck. A later <c>GattServicesChanged</c> ends the link and the next
/// attempt discovers again.</para>
/// <para><b>Shared access.</b> <see cref="GattDeviceService.OpenAsync"/> with
/// <see cref="GattSharingMode.SharedReadAndWrite"/> (Windows 10 1703,
/// https://learn.microsoft.com/uwp/api/windows.devices.bluetooth.genericattributeprofile.gattdeviceservice.openasync).
/// The app never opens the HID service (0x1812): it belongs to the system's HID-over-GATT driver.</para>
/// <para><b>Connection.</b> The app does not set <see cref="GattSession.MaintainConnection"/> and never connects: it opens
/// only while the system reports the deck connected. Disposing every object releases the app's use only; Windows
/// disconnects a device after all references are gone and no one else uses it
/// (https://learn.microsoft.com/windows/apps/develop/devices-sensors/gatt-client), and the HID driver keeps using it.
/// An undisposed <see cref="GattDeviceService"/> keeps the device in use by this app, so every object is disposed on
/// every path.</para>
/// <para><b>Back-pressure.</b> Each piece is written with <see cref="GattWriteOption.WriteWithoutResponse"/> and awaited;
/// the next piece goes out only after Windows has taken the previous one.</para>
/// </remarks>
internal sealed class GattDataConnection : IBluetoothConnection
{
    private static readonly TimeSpan UnsubscribeTimeout = TimeSpan.FromSeconds(2);

    private readonly BluetoothLEDevice _device;
    private readonly GattSession _session;
    private readonly GattDeviceService _service;
    private readonly GattCharacteristic _rx;
    private readonly GattCharacteristic _tx;
    private readonly IBluetoothReceiver _receiver;
    private readonly ILinkLog _log;
    private readonly object _receiveGate = new();
    private bool _subscribed;
    private int _lost;
    private int _disposed;

    private GattDataConnection(BluetoothLEDevice device, GattSession session, GattDeviceService service,
        GattCharacteristic rx, GattCharacteristic tx, IBluetoothReceiver receiver, ILinkLog log)
    {
        _device = device;
        _session = session;
        _service = service;
        _rx = rx;
        _tx = tx;
        _receiver = receiver;
        _log = log;
        Description = device.Name;
    }

    public string Description { get; }

    public int AttMtu
    {
        get
        {
            try
            {
                // GattSession.MaxPduSize is the negotiated ATT MTU; it may change at any time (MaxPduSizeChanged).
                return _session.MaxPduSize;
            }
            catch (Exception ex) when (WindowsBluetooth.IsWinRtFailure(ex) || ex is ObjectDisposedException)
            {
                return LinkLimits.MinAttMtu;
            }
        }
    }

    public static async Task<GattDataConnection> OpenAsync(string deviceId, IBluetoothReceiver receiver, ILinkLog log,
        CancellationToken cancellationToken)
    {
        BluetoothLEDevice? device = null;
        GattSession? session = null;
        GattDeviceService? service = null;
        GattDataConnection? connection = null;
        try
        {
            device = await BluetoothLEDevice.FromIdAsync(deviceId).AsTask(cancellationToken).ConfigureAwait(false)
                     ?? throw new IOException("device not found");
            // Never connect: the system connects the paired deck as a keyboard. Uncached discovery would connect.
            if (device.ConnectionStatus != BluetoothConnectionStatus.Connected) throw new IOException("device not connected");

            session = await GattSession.FromDeviceIdAsync(device.BluetoothDeviceId).AsTask(cancellationToken).ConfigureAwait(false)
                      ?? throw new IOException("no GATT session");

            var services = await device.GetGattServicesForUuidAsync(BluetoothUuids.Service, BluetoothCacheMode.Uncached)
                .AsTask(cancellationToken).ConfigureAwait(false);
            if (services.Status != GattCommunicationStatus.Success)
            {
                foreach (var s in services.Services ?? []) s.Dispose();
                throw new IOException($"service discovery: {services.Status}");
            }
            foreach (var extra in services.Services.Skip(1)) extra.Dispose();
            service = services.Services.FirstOrDefault() ?? throw new IOException("data service missing");

            var open = await service.OpenAsync(GattSharingMode.SharedReadAndWrite).AsTask(cancellationToken).ConfigureAwait(false);
            if (open is not (GattOpenStatus.Success or GattOpenStatus.AlreadyOpened))
                throw new IOException($"open service: {open}");

            var rx = await FindAsync(service, BluetoothUuids.Rx, GattCharacteristicProperties.WriteWithoutResponse, cancellationToken)
                .ConfigureAwait(false);
            var tx = await FindAsync(service, BluetoothUuids.Tx, GattCharacteristicProperties.Notify, cancellationToken)
                .ConfigureAwait(false);

            connection = new GattDataConnection(device, session, service, rx, tx, receiver, log);
            connection.Hook();
            // The CCCD needs an encrypted, authenticated link: a deck paired without the code answers with an error.
            var status = await tx.WriteClientCharacteristicConfigurationDescriptorAsync(
                    GattClientCharacteristicConfigurationDescriptorValue.Notify)
                .AsTask(cancellationToken).ConfigureAwait(false);
            if (status != GattCommunicationStatus.Success) throw new IOException($"subscribe: {status}");
            connection._subscribed = true;
            log.Write(LogLevel.Debug, $"bluetooth {connection.Description}: subscribed, ATT MTU {connection.AttMtu}");
            return connection;
        }
        catch (Exception ex) when (ex is not OperationCanceledException)
        {
            if (connection is not null) await connection.DisposeAsync().ConfigureAwait(false);
            else Release(device, session, service);
            throw ex as IOException ?? new IOException($"Bluetooth open failed ({WindowsBluetooth.Describe(ex)})", ex);
        }
        catch (OperationCanceledException)
        {
            if (connection is not null) await connection.DisposeAsync().ConfigureAwait(false);
            else Release(device, session, service);
            throw;
        }
    }

    private static async Task<GattCharacteristic> FindAsync(GattDeviceService service, Guid uuid,
        GattCharacteristicProperties required, CancellationToken cancellationToken)
    {
        var result = await service.GetCharacteristicsForUuidAsync(uuid, BluetoothCacheMode.Uncached)
            .AsTask(cancellationToken).ConfigureAwait(false);
        if (result.Status != GattCommunicationStatus.Success) throw new IOException($"characteristic {uuid}: {result.Status}");
        var characteristic = result.Characteristics.FirstOrDefault() ?? throw new IOException($"characteristic {uuid} missing");
        if ((characteristic.CharacteristicProperties & required) != required)
            throw new IOException($"characteristic {uuid} lacks {required}");
        return characteristic;
    }

    private void Hook()
    {
        _tx.ValueChanged += OnValueChanged;
        _device.ConnectionStatusChanged += OnConnectionStatusChanged;
        _device.GattServicesChanged += OnGattServicesChanged;
        _session.SessionStatusChanged += OnSessionStatusChanged;
    }

    private void Unhook()
    {
        _tx.ValueChanged -= OnValueChanged;
        _device.ConnectionStatusChanged -= OnConnectionStatusChanged;
        _device.GattServicesChanged -= OnGattServicesChanged;
        _session.SessionStatusChanged -= OnSessionStatusChanged;
    }

    private void OnValueChanged(GattCharacteristic sender, GattValueChangedEventArgs args)
    {
        if (Volatile.Read(ref _lost) != 0 || Volatile.Read(ref _disposed) != 0) return;
        byte[] piece;
        try
        {
            piece = args.CharacteristicValue.ToArray();
        }
        catch (Exception ex) when (WindowsBluetooth.IsWinRtFailure(ex))
        {
            return; // a lost piece: the frame's CRC catches it
        }
        // Notifications of one characteristic arrive in order; the lock keeps the receiver single-threaded.
        lock (_receiveGate) _receiver.OnPiece(piece);
    }

    private void OnConnectionStatusChanged(BluetoothLEDevice sender, object args)
    {
        try
        {
            if (sender.ConnectionStatus == BluetoothConnectionStatus.Disconnected) Lose("disconnected");
        }
        catch (Exception ex) when (WindowsBluetooth.IsWinRtFailure(ex))
        {
            Lose("device gone");
        }
    }

    // Attribute handles may have changed (firmware update): drop this link, the next one discovers afresh.
    private void OnGattServicesChanged(BluetoothLEDevice sender, object args) => Lose("services changed");

    private void OnSessionStatusChanged(GattSession sender, GattSessionStatusChangedEventArgs args)
    {
        if (args.Status == GattSessionStatus.Closed) Lose($"session closed ({args.Error})");
    }

    private void Lose(string reason)
    {
        if (Interlocked.Exchange(ref _lost, 1) != 0) return;
        _log.Write(LogLevel.Info, $"bluetooth {Description}: {reason}");
        _receiver.OnLost(reason);
    }

    public async ValueTask WriteAsync(ReadOnlyMemory<byte> piece, CancellationToken cancellationToken)
    {
        if (Volatile.Read(ref _lost) != 0 || Volatile.Read(ref _disposed) != 0) throw new IOException("Bluetooth link gone");
        GattWriteResult result;
        try
        {
            result = await _rx.WriteValueWithResultAsync(piece.ToArray().AsBuffer(), GattWriteOption.WriteWithoutResponse)
                .AsTask(cancellationToken).ConfigureAwait(false);
        }
        catch (Exception ex) when (ex is not OperationCanceledException)
        {
            throw new IOException($"Bluetooth write failed ({WindowsBluetooth.Describe(ex)})", ex);
        }
        if (result.Status != GattCommunicationStatus.Success) throw new IOException($"Bluetooth write: {result.Status}");
    }

    public async ValueTask DisposeAsync()
    {
        if (Interlocked.Exchange(ref _disposed, 1) != 0) return;
        try
        {
            Unhook();
        }
        catch (Exception ex) when (WindowsBluetooth.IsWinRtFailure(ex) || ex is ObjectDisposedException)
        {
        }
        // Unsubscribe (LINK.md: the transport ends when the host unsubscribes), but only while connected: writing the
        // CCCD of a disconnected deck would make Windows try to connect.
        if (_subscribed && Volatile.Read(ref _lost) == 0)
        {
            try
            {
                if (_device.ConnectionStatus == BluetoothConnectionStatus.Connected)
                {
                    using var timeout = new CancellationTokenSource(UnsubscribeTimeout);
                    await _tx.WriteClientCharacteristicConfigurationDescriptorAsync(GattClientCharacteristicConfigurationDescriptorValue.None)
                        .AsTask(timeout.Token).ConfigureAwait(false);
                }
            }
            catch (Exception ex) when (WindowsBluetooth.IsWinRtFailure(ex) || ex is OperationCanceledException or ObjectDisposedException)
            {
                _log.Write(LogLevel.Debug, $"bluetooth {Description}: unsubscribe failed ({WindowsBluetooth.Describe(ex)})");
            }
        }
        Release(_device, _session, _service);
    }

    /// <summary>Disposes service, session and device, in that order; never throws.</summary>
    private static void Release(BluetoothLEDevice? device, GattSession? session, GattDeviceService? service)
    {
        foreach (var disposable in new IDisposable?[] { service, session, device })
        {
            try
            {
                disposable?.Dispose();
            }
            catch (Exception ex) when (WindowsBluetooth.IsWinRtFailure(ex) || ex is ObjectDisposedException)
            {
            }
        }
    }
}
