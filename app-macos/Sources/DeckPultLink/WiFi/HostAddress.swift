import Darwin
import Foundation

/// Picks the address a deck should use to reach this computer when mDNS finds nothing (`WifiConfig.host_address`).
///
/// The deck sits in the local network, so the address must belong to a real network interface (Wi-Fi or Ethernet),
/// not to a VPN tunnel, AirDrop, a bridge for virtual machines or loopback. Among those, the interface that carries the
/// default route wins, then private addresses (RFC 1918) before others.
public enum HostAddress {
    public struct Candidate: Sendable, Equatable {
        public var interface: String
        public var address: String
        public init(interface: String, address: String) {
            self.interface = interface
            self.address = address
        }
    }

    /// Interface name prefixes that never lead to the local network the deck is in.
    static let excludedPrefixes = ["lo", "utun", "ipsec", "ppp", "awdl", "llw", "gif", "stf", "anpi", "ap", "bridge", "vmnet", "tap", "tun"]

    /// Chooses among candidates. `defaultRouteInterface` is the interface the system routes outside traffic through.
    public static func pick(_ candidates: [Candidate], defaultRouteInterface: String?) -> String? {
        let usable = candidates.filter { candidate in
            !excludedPrefixes.contains { candidate.interface.hasPrefix($0) }
                && !candidate.address.hasPrefix("169.254.")
                && !candidate.address.hasPrefix("127.")
        }
        return usable.min { rank($0, defaultRouteInterface) < rank($1, defaultRouteInterface) }?.address
    }

    private static func rank(_ candidate: Candidate, _ defaultRoute: String?) -> (Int, Int, String) {
        (candidate.interface == defaultRoute ? 0 : 1, isPrivate(candidate.address) ? 0 : 1, candidate.interface)
    }

    static func isPrivate(_ address: String) -> Bool {
        let parts = address.split(separator: ".").compactMap { Int($0) }
        guard parts.count == 4 else { return false }
        return parts[0] == 10 || (parts[0] == 172 && (16...31).contains(parts[1])) || (parts[0] == 192 && parts[1] == 168)
    }

    /// The best address on this Mac right now, or nil if it is in no network.
    public static func current() -> String? {
        pick(systemCandidates(), defaultRouteInterface: defaultRouteInterface())
    }

    /// IPv4 addresses of interfaces that are up and running.
    static func systemCandidates() -> [Candidate] {
        var list: UnsafeMutablePointer<ifaddrs>?
        guard getifaddrs(&list) == 0, let first = list else { return [] }
        defer { freeifaddrs(list) }
        var result: [Candidate] = []
        for entry in sequence(first: first, next: { $0.pointee.ifa_next }) {
            let flags = Int32(entry.pointee.ifa_flags)
            guard flags & IFF_UP != 0, flags & IFF_RUNNING != 0, flags & IFF_LOOPBACK == 0,
                  let address = entry.pointee.ifa_addr, address.pointee.sa_family == UInt8(AF_INET)
            else { continue }
            var host = [CChar](repeating: 0, count: Int(NI_MAXHOST))
            guard getnameinfo(address, socklen_t(address.pointee.sa_len), &host, socklen_t(host.count), nil, 0,
                              NI_NUMERICHOST) == 0
            else { continue }
            result.append(Candidate(interface: String(validatingCString: entry.pointee.ifa_name) ?? "", address: Self.string(host)))
        }
        return result
    }

    private static func string(_ buffer: [CChar]) -> String {
        String(decoding: buffer.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
    }

    /// The interface of the default route, found by connecting a UDP socket (which sends nothing) to a documentation
    /// address and asking which local address the system chose.
    static func defaultRouteInterface() -> String? {
        let fd = socket(AF_INET, SOCK_DGRAM, 0)
        guard fd >= 0 else { return nil }
        defer { Darwin.close(fd) }
        var remote = sockaddr_in()
        remote.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        remote.sin_family = sa_family_t(AF_INET)
        remote.sin_port = in_port_t(9).bigEndian
        inet_pton(AF_INET, "192.0.2.1", &remote.sin_addr)
        let connected = withUnsafePointer(to: &remote) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { connect(fd, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) }
        }
        guard connected == 0 else { return nil }
        var local = sockaddr_in()
        var length = socklen_t(MemoryLayout<sockaddr_in>.size)
        let named = withUnsafeMutablePointer(to: &local) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { getsockname(fd, $0, &length) }
        }
        guard named == 0 else { return nil }
        var buffer = [CChar](repeating: 0, count: Int(INET_ADDRSTRLEN))
        guard inet_ntop(AF_INET, &local.sin_addr, &buffer, socklen_t(buffer.count)) != nil else { return nil }
        let address = Self.string(buffer)
        return systemCandidates().first { $0.address == address }?.interface
    }
}
