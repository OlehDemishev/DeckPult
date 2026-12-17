using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using Google.Protobuf;

namespace DeckPult.Core.Wifi;

public enum WifiSetupResult
{
    Sent,
    /// <summary>The deck has no USB (or Bluetooth) link: WifiConfig is refused over Wi-Fi.</summary>
    NoCableLink,
    /// <summary>This computer has no usable address in a local network.</summary>
    NoNetworkAddress,
    /// <summary>The Wi-Fi listener could not start.</summary>
    ListenerFailed,
    /// <summary>Network name not 1–32 bytes of UTF-8, or password longer than 64 bytes (the deck's field sizes).</summary>
    Invalid,
    SendFailed,
}

/// <summary>
/// Sends <c>WifiConfig</c> to a deck over USB or Bluetooth (LINK.md, "Set-up"). Makes a fresh 32-byte key per set-up.
/// The password passes straight into the message: it is not stored and never logged.
/// </summary>
public sealed class WifiSetup
{
    private static readonly LinkKind[] CableLinks = [LinkKind.Usb, LinkKind.Bluetooth];

    private readonly DeckRegistry _registry;
    private readonly ILinkKeyStore _keys;
    private readonly WifiHost _wifi;
    private readonly HostIdentity _host;
    private readonly Func<IPAddress?> _localAddress;
    private readonly ILinkLog _log;

    public WifiSetup(DeckRegistry registry, ILinkKeyStore keys, WifiHost wifi, HostIdentity host,
        Func<IPAddress?> localAddress, ILinkLog log)
    {
        _registry = registry;
        _keys = keys;
        _wifi = wifi;
        _host = host;
        _localAddress = localAddress;
        _log = log;
    }

    public static bool CanSetUp(DeckSnapshot deck) => deck.Links.Any(CableLinks.Contains) && !deck.VersionMismatch;

    public static bool IsValid(string ssid, string password) =>
        ssid.Length > 0 && Utf8Text.ByteCount(ssid) <= Utf8Text.MaxSsidBytes
        && Utf8Text.ByteCount(password) <= Utf8Text.MaxPasswordBytes;

    public async Task<WifiSetupResult> ConnectAsync(string deviceId, string ssid, string password, CancellationToken cancellationToken = default)
    {
        if (!IsValid(ssid, password)) return WifiSetupResult.Invalid;
        if (_registry.Find(deviceId) is not { } deck || !CanSetUp(deck)) return WifiSetupResult.NoCableLink;
        var address = _localAddress();
        if (address is null) return WifiSetupResult.NoNetworkAddress;

        var previous = _keys.Get(deviceId);
        var key = RandomNumberGenerator.GetBytes(WifiHandshake.KeyLength);
        try
        {
            _keys.Set(deviceId, key);
            int port;
            try
            {
                port = await _wifi.EnsureRunningAsync().ConfigureAwait(false);
            }
            catch (SocketException)
            {
                Restore(deviceId, previous);
                return WifiSetupResult.ListenerFailed;
            }

            var config = new Envelope
            {
                WifiConfig = new WifiConfig
                {
                    Ssid = ssid,
                    Password = password,
                    HostId = _host.HostId,
                    LinkKey = ByteString.CopyFrom(key),
                    HostAddress = address.ToString(),
                    Port = (uint)port,
                },
            };
            var result = await _registry.SendAsync(deviceId, config, CableLinks, cancellationToken).ConfigureAwait(false);
            if (result != SendResult.Sent)
            {
                Restore(deviceId, previous);
                _log.Write(LogLevel.Warning, $"wifi set-up of {deviceId}: not sent ({result})");
                return result == SendResult.Closed ? WifiSetupResult.NoCableLink : WifiSetupResult.SendFailed;
            }
            _log.Write(LogLevel.Info, $"wifi set-up of {deviceId}: sent (host address {address}, port {port})");
            return WifiSetupResult.Sent;
        }
        catch (OperationCanceledException)
        {
            Restore(deviceId, previous);
            throw;
        }
        finally
        {
            CryptographicOperations.ZeroMemory(key);
            if (previous is not null) CryptographicOperations.ZeroMemory(previous);
        }
    }

    /// <summary>Tells the deck to forget network and key (empty ssid), then deletes the key here.</summary>
    public async Task<WifiSetupResult> TurnOffAsync(string deviceId, CancellationToken cancellationToken = default)
    {
        if (_registry.Find(deviceId) is not { } deck || !deck.Links.Any(CableLinks.Contains)) return WifiSetupResult.NoCableLink;
        var result = await _registry.SendAsync(deviceId, new Envelope { WifiConfig = new WifiConfig() }, CableLinks, cancellationToken)
            .ConfigureAwait(false);
        if (result != SendResult.Sent)
            return result == SendResult.Closed ? WifiSetupResult.NoCableLink : WifiSetupResult.SendFailed;
        _keys.Delete(deviceId); // WifiHost then closes its Wi-Fi links and stops listening if it was the last key
        _log.Write(LogLevel.Info, $"wifi of {deviceId}: turned off, key deleted");
        return WifiSetupResult.Sent;
    }

    private void Restore(string deviceId, byte[]? previous)
    {
        if (previous is null) _keys.Delete(deviceId);
        else _keys.Set(deviceId, previous);
    }

    /// <summary>i18n key for a <c>WifiStatus.state</c>.</summary>
    public static string StateKey(WifiState state) => state switch
    {
        WifiState.Connecting => "wifi.state.connecting",
        WifiState.WrongPassword => "wifi.state.wrong_password",
        WifiState.NetworkNotFound => "wifi.state.not_found",
        WifiState.SearchingHost => "wifi.state.searching",
        WifiState.Connected => "wifi.state.connected",
        _ => "wifi.state.off",
    };

    /// <summary>i18n key for a failed set-up (keys from feat/phase-2-link-protocol). Null: nothing to show.</summary>
    public static string? ResultKey(WifiSetupResult result) => result switch
    {
        WifiSetupResult.Sent => null,
        WifiSetupResult.Invalid => null, // Connect is disabled until the input is valid
        WifiSetupResult.NoCableLink => "wifi.needs_cable",
        WifiSetupResult.NoNetworkAddress or WifiSetupResult.ListenerFailed => "wifi.error.listen",
        _ => "wifi.error.send",
    };
}
