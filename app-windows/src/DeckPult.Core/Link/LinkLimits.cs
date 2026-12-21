namespace DeckPult.Core.Link;

/// <summary>Numbers fixed by docs/LINK.md.</summary>
public static class LinkLimits
{
    /// <summary>Largest encoded <c>Envelope</c> (LINK.md, Session rule 5).</summary>
    public const int MaxEnvelopeBytes = 33_024;

    /// <summary>USB vendor ID of Espressif; the app opens no other serial ports.</summary>
    public const int EspressifVendorId = 0x303A;

    public static readonly TimeSpan PingInterval = TimeSpan.FromSeconds(5);
    public static readonly TimeSpan SilenceTimeout = TimeSpan.FromSeconds(15);
    /// <summary>USB and Bluetooth: the host opens with <c>Ping</c> seq 1 this often until <c>Hello</c> (LINK.md, "Opening").</summary>
    public static readonly TimeSpan OpeningPingInterval = TimeSpan.FromSeconds(1);

    /// <summary>USB and Bluetooth: no <c>Hello</c> this long after opening ends the attempt.</summary>
    public static readonly TimeSpan HelloTimeout = TimeSpan.FromSeconds(5);

    public static readonly TimeSpan UsbBusyRetry = TimeSpan.FromSeconds(5);

    /// <summary>Bluetooth: a deck that gave no <c>Hello</c>, or whose service could not be opened, is tried again after
    /// this long at the earliest, or as soon as it reconnects (LINK.md, "Bluetooth", "Opening").</summary>
    public static readonly TimeSpan BluetoothRetry = TimeSpan.FromSeconds(30);

    /// <summary>Bluetooth: an established link that ended while the system still holds the connection (deck hung,
    /// services changed) is tried again after this long. LINK.md does not say; the USB value is used.</summary>
    public static readonly TimeSpan BluetoothRetryAfterLoss = TimeSpan.FromSeconds(5);

    /// <summary>Bluetooth: how often the app looks at the paired decks besides the system's change notifications.</summary>
    public static readonly TimeSpan BluetoothRescanInterval = TimeSpan.FromSeconds(5);

    /// <summary>
    /// Bluetooth: time allowed to write one whole frame. A 33 KB envelope needs about 1 700 writes at the smallest
    /// ATT MTU (23), so the 5 s of the other links is too short.
    /// </summary>
    public static readonly TimeSpan BluetoothWriteTimeout = TimeSpan.FromSeconds(15);

    /// <summary>ATT header of a write or notification: a piece is at most ATT MTU - 3 bytes (LINK.md, "Bytes").</summary>
    public const int AttHeaderBytes = 3;

    /// <summary>Smallest ATT MTU allowed by the Bluetooth Core specification (LE).</summary>
    public const int MinAttMtu = 23;

    public const int WifiDefaultPort = 47_800;
    public const string WifiPath = "/deck";
    public const int WifiMaxUnauthenticated = 8;
    public static readonly TimeSpan WifiAuthTimeout = TimeSpan.FromSeconds(5);
    public const string MdnsServiceType = "_deckpult._tcp";
}

/// <summary>Kinds of link, best first (LINK.md: USB, then Bluetooth, then Wi-Fi).</summary>
public enum LinkKind
{
    Usb = 0,
    /// <summary>The deck's data service over the system's Bluetooth LE connection (LINK.md, "Bluetooth").</summary>
    Bluetooth = 1,
    Wifi = 2,
}

public static class LinkKindExtensions
{
    /// <summary>i18n key of the link's name (<c>link.usb</c>, …).</summary>
    public static string StringKey(this LinkKind kind) => kind switch
    {
        LinkKind.Usb => "link.usb",
        LinkKind.Bluetooth => "link.bluetooth",
        _ => "link.wifi",
    };
}
