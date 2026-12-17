using System.Net;
using System.Net.NetworkInformation;
using System.Net.Sockets;

namespace DeckPult.Core.Wifi;

/// <summary>What <see cref="LocalAddress"/> needs to know about one network interface.</summary>
public sealed record InterfaceCandidate(
    string Name,
    string Description,
    NetworkInterfaceType Type,
    bool IsUp,
    IPAddress Address,
    bool HasIpv4Gateway,
    bool IsDefaultRoute);

/// <summary>
/// Picks <c>WifiConfig.host_address</c>: the IPv4 address of the interface that really reaches the local network,
/// not a virtual adapter (Hyper-V, WSL, VirtualBox, VMware, VPN, Docker…).
/// </summary>
public static class LocalAddress
{
    private static readonly string[] VirtualHints =
    [
        "hyper-v", "vethernet", "virtualbox", "vmware", "vmnet", "wsl", "docker", "tap-", "tap adapter", "tun",
        "wireguard", "vpn", "zerotier", "tailscale", "npcap", "loopback", "bluetooth", "teredo", "isatap",
    ];

    /// <summary>Best candidate, or null if none is usable.</summary>
    public static IPAddress? Choose(IEnumerable<InterfaceCandidate> candidates) =>
        candidates
            .Where(c => c.IsUp && c.Address.AddressFamily == AddressFamily.InterNetwork && IsPrivateLan(c.Address))
            .Where(c => c.Type is NetworkInterfaceType.Ethernet or NetworkInterfaceType.Wireless80211
                or NetworkInterfaceType.GigabitEthernet or NetworkInterfaceType.FastEthernetT or NetworkInterfaceType.FastEthernetFx)
            .Where(c => !LooksVirtual(c))
            .OrderByDescending(c => c.HasIpv4Gateway)
            .ThenByDescending(c => c.IsDefaultRoute)
            .ThenByDescending(c => c.Type == NetworkInterfaceType.Wireless80211) // the deck is on Wi-Fi too
            .ThenBy(c => c.Name, StringComparer.Ordinal)
            .Select(c => c.Address)
            .FirstOrDefault();

    public static bool LooksVirtual(InterfaceCandidate candidate)
    {
        var text = (candidate.Name + " " + candidate.Description).ToLowerInvariant();
        return VirtualHints.Any(text.Contains);
    }

    /// <summary>RFC 1918 ranges: a deck in a home network reaches only these. Link-local (169.254) is excluded.</summary>
    public static bool IsPrivateLan(IPAddress address)
    {
        var b = address.GetAddressBytes();
        return b.Length == 4 && (b[0] == 10 || (b[0] == 172 && b[1] is >= 16 and <= 31) || (b[0] == 192 && b[1] == 168));
    }

    /// <summary>Reads this computer's interfaces. Never throws.</summary>
    public static IPAddress? ChooseForThisComputer()
    {
        try
        {
            var routed = DefaultRouteAddress();
            var candidates = new List<InterfaceCandidate>();
            foreach (var nic in NetworkInterface.GetAllNetworkInterfaces())
            {
                IPInterfaceProperties properties;
                try
                {
                    properties = nic.GetIPProperties();
                }
                catch (NetworkInformationException)
                {
                    continue;
                }
                var hasGateway = properties.GatewayAddresses.Any(g =>
                    g.Address.AddressFamily == AddressFamily.InterNetwork && !g.Address.Equals(IPAddress.Any));
                foreach (var unicast in properties.UnicastAddresses)
                {
                    if (unicast.Address.AddressFamily != AddressFamily.InterNetwork) continue;
                    candidates.Add(new InterfaceCandidate(nic.Name, nic.Description, nic.NetworkInterfaceType,
                        nic.OperationalStatus == OperationalStatus.Up, unicast.Address, hasGateway,
                        routed is not null && routed.Equals(unicast.Address)));
                }
            }
            return Choose(candidates);
        }
        catch (Exception ex) when (ex is NetworkInformationException or SocketException or PlatformNotSupportedException)
        {
            return null;
        }
    }

    /// <summary>The local address the system would use for the default route (a UDP "connect" sends nothing).</summary>
    private static IPAddress? DefaultRouteAddress()
    {
        try
        {
            using var socket = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
            socket.Connect(new IPEndPoint(IPAddress.Parse("192.0.2.1"), 9)); // TEST-NET-1, never contacted
            return (socket.LocalEndPoint as IPEndPoint)?.Address;
        }
        catch (SocketException)
        {
            return null;
        }
    }
}
