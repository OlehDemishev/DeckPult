namespace DeckPult.Core.Bluetooth;

/// <summary>UUIDs of the deck's data service (LINK.md, "Bluetooth").</summary>
public static class BluetoothUuids
{
    /// <summary>Primary service, not advertised, next to the HID service on the keyboard's connection.</summary>
    public static readonly Guid Service = new("321d0001-f23a-4a49-81aa-393886b936f1");

    /// <summary>Host to deck: write without response (encrypted and authenticated).</summary>
    public static readonly Guid Rx = new("321d0002-f23a-4a49-81aa-393886b936f1");

    /// <summary>Deck to host: notify; its CCCD needs an encrypted and authenticated link.</summary>
    public static readonly Guid Tx = new("321d0003-f23a-4a49-81aa-393886b936f1");
}

/// <summary>A deck that is paired with this computer and offers the data service.</summary>
/// <param name="Id">Stable id of the paired device (Windows: the Bluetooth LE device id). Never a secret.</param>
/// <param name="Name">The system's name for the device, for logs.</param>
/// <param name="IsConnected">The system currently holds a connection to it (the app never connects or pairs itself).</param>
public sealed record BluetoothDeviceInfo(string Id, string Name, bool IsConnected);

/// <summary>Bluetooth is not there, switched off or refused by the system. Never fatal: USB and Wi-Fi carry on.</summary>
public sealed class BluetoothUnavailableException(string message, Exception? inner = null) : IOException(message, inner);

/// <summary>Receives what arrives on an open data service. Called on the platform's threads, one call at a time.</summary>
public interface IBluetoothReceiver
{
    /// <summary>One TX notification: a piece of the deck's byte stream, of any size.</summary>
    void OnPiece(ReadOnlySpan<byte> piece);

    /// <summary>The connection, the subscription or the service is gone (disconnect, adapter off, services changed).</summary>
    void OnLost(string reason);
}

/// <summary>
/// Platform side of Bluetooth: paired decks with the data service and the system's change notifications. Windows:
/// <c>DeckPult.Windows.WindowsBluetooth</c> (WinRT). The app never scans for advertisements and never pairs.
/// </summary>
public interface IBluetoothProvider
{
    /// <summary>
    /// Paired devices that offer the data service. Empty while Bluetooth is off or missing. May throw
    /// <see cref="IOException"/> when the system cannot be asked.
    /// </summary>
    IReadOnlyList<BluetoothDeviceInfo> GetDevices();

    /// <summary>A deck was paired or removed, connected or disconnected, changed its services, or the adapter
    /// was switched. May fire on any thread, possibly several times per change.</summary>
    event Action? DevicesChanged;

    /// <summary>
    /// Opens the data service of a connected deck in shared mode, finds RX and TX without trusting cached handles, and
    /// subscribes to TX. Pieces and loss go to <paramref name="receiver"/> from the moment the subscription exists.
    /// Throws <see cref="IOException"/> (or <see cref="BluetoothUnavailableException"/>) when that is not possible.
    /// </summary>
    Task<IBluetoothConnection> OpenAsync(string deviceId, IBluetoothReceiver receiver, CancellationToken cancellationToken);
}

/// <summary>
/// The app's own use of one deck's data service. Disposing it unsubscribes and releases every system object, but never
/// disconnects or unpairs the system's connection (the deck's keyboard keeps working).
/// </summary>
public interface IBluetoothConnection : IAsyncDisposable
{
    /// <summary>For logs only.</summary>
    string Description { get; }

    /// <summary>Negotiated ATT MTU right now; it may change while the link is open.</summary>
    int AttMtu { get; }

    /// <summary>
    /// Writes one piece (at most <see cref="AttMtu"/> - 3 bytes) to RX without response. Completes once the system has
    /// taken it, so awaiting each write is the back-pressure. Throws <see cref="IOException"/> if the link is gone.
    /// </summary>
    ValueTask WriteAsync(ReadOnlyMemory<byte> piece, CancellationToken cancellationToken);
}
