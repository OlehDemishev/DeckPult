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
    public static readonly TimeSpan UsbOpeningPingInterval = TimeSpan.FromSeconds(1);
    public static readonly TimeSpan UsbHelloTimeout = TimeSpan.FromSeconds(5);
    public static readonly TimeSpan UsbBusyRetry = TimeSpan.FromSeconds(5);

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
    /// <summary>Reserved: the Bluetooth (GATT) transport is defined after risk test R1. Nothing creates it yet.</summary>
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
