using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;
using static DeckPult.Windows.NativeMethods;

namespace DeckPult.Windows;

/// <summary>
/// mDNS advertisement through the DNS-SD API built into Windows (dnsapi.dll: DnsServiceConstructInstance,
/// DnsServiceRegister, DnsServiceDeRegister). Microsoft documents it for "Windows 10" desktop apps without naming a
/// build; the functions were added to windns.h with the Windows 10 SDK. If the export is missing, the app says so in
/// the log and decks fall back to <c>WifiConfig.host_address</c>. Registration ends with the process.
/// </summary>
public sealed class DnsSdAdvertiser : IServiceAdvertiser, IDisposable
{
    private readonly ILinkLog _log;
    private readonly DnsServiceRegisterComplete _callback; // kept alive for every pending registration
    private readonly IntPtr _callbackPointer;
    private readonly object _gate = new();
    private readonly Dictionary<IntPtr, Registration> _registrations = [];
    private Registration? _current;
    private long _nextContext;
    private bool _unavailable;

    public DnsSdAdvertiser(ILinkLog log)
    {
        _log = log;
        _callback = OnComplete;
        _callbackPointer = Marshal.GetFunctionPointerForDelegate(_callback);
    }

    public void Advertise(string hostId, int port, IPAddress? address)
    {
        lock (_gate)
        {
            if (_unavailable) return;
            WithdrawLocked();
            try
            {
                _current = Register(hostId, port, address);
            }
            catch (Exception ex) when (ex is EntryPointNotFoundException or DllNotFoundException)
            {
                _unavailable = true;
                _log.Write(LogLevel.Warning, "mdns: DNS-SD API not available on this Windows; decks use the stored address");
            }
        }
    }

    public void Withdraw()
    {
        lock (_gate) WithdrawLocked();
    }

    private Registration? Register(string hostId, int port, IPAddress? address)
    {
        var hostName = Dns.GetHostName();
        // Instance names may not contain dots; the TXT record carries the real id.
        var instance = $"DeckPult {hostName.Split('.')[0]} {hostId[..8]}";
        var serviceName = $"{instance}.{LinkLimits.MdnsServiceType}.local";

        IntPtr ip4 = IntPtr.Zero;
        if (address is { AddressFamily: AddressFamily.InterNetwork })
        {
            ip4 = Marshal.AllocHGlobal(4);
            Marshal.Copy(address.GetAddressBytes(), 0, ip4, 4); // IP4_ADDRESS: network byte order, as in memory
        }
        IntPtr serviceInstance;
        try
        {
            serviceInstance = DnsServiceConstructInstance(serviceName, hostName.Split('.')[0] + ".local", ip4, IntPtr.Zero,
                (ushort)port, 0, 0, 1, ["id"], [hostId]);
        }
        finally
        {
            if (ip4 != IntPtr.Zero) Marshal.FreeHGlobal(ip4);
        }
        if (serviceInstance == IntPtr.Zero)
        {
            _log.Write(LogLevel.Warning, "mdns: could not build the service instance");
            return null;
        }

        var context = new IntPtr(Interlocked.Increment(ref _nextContext));
        var request = Marshal.AllocHGlobal(Marshal.SizeOf<DNS_SERVICE_REGISTER_REQUEST>());
        Marshal.StructureToPtr(new DNS_SERVICE_REGISTER_REQUEST
        {
            Version = DNS_QUERY_REQUEST_VERSION1,
            InterfaceIndex = 0,
            pServiceInstance = serviceInstance,
            pRegisterCompletionCallback = _callbackPointer,
            pQueryContext = context,
            hCredentials = IntPtr.Zero,
            unicastEnabled = 0, // mDNS
        }, request, false);

        var registration = new Registration(context, request, serviceInstance);
        _registrations[context] = registration;
        var status = DnsServiceRegister(request, IntPtr.Zero);
        if (status != DNS_REQUEST_PENDING)
        {
            _registrations.Remove(context);
            Free(registration);
            _log.Write(LogLevel.Warning, $"mdns: registration refused (status {status})");
            return null;
        }
        _log.Write(LogLevel.Info, $"mdns: advertising {LinkLimits.MdnsServiceType} on port {port}");
        return registration;
    }

    private void WithdrawLocked()
    {
        if (_current is not { } registration) return;
        _current = null;
        registration.Withdrawn = true;
        var status = DnsServiceDeRegister(registration.Request, IntPtr.Zero);
        if (status != DNS_REQUEST_PENDING)
        {
            // No callback will come for it.
            _registrations.Remove(registration.Context);
            Free(registration);
        }
    }

    /// <summary>
    /// Called by Windows once when registration completes and once when deregistration completes. Memory of a withdrawn
    /// registration is freed after the second call; if Windows never makes it, a few hundred bytes stay allocated.
    /// </summary>
    private void OnComplete(uint status, IntPtr context, IntPtr instance)
    {
        try
        {
            if (instance != IntPtr.Zero) DnsServiceFreeInstance(instance); // a copy that belongs to us
            lock (_gate)
            {
                if (!_registrations.TryGetValue(context, out var registration)) return;
                registration.Callbacks++;
                if (registration.Callbacks == 1 && status != 0)
                    _log.Write(LogLevel.Warning, $"mdns: registration failed (status {status})");
                // First callback: registered. Second: deregistered; only then is the request memory unused.
                if (!registration.Withdrawn || registration.Callbacks < 2) return;
                _registrations.Remove(context);
                Free(registration);
            }
        }
        catch (Exception)
        {
            // Never let an exception cross into native code.
        }
    }

    private static void Free(Registration registration)
    {
        DnsServiceFreeInstance(registration.Instance);
        Marshal.FreeHGlobal(registration.Request);
    }

    public void Dispose() => Withdraw();

    private sealed class Registration(IntPtr context, IntPtr request, IntPtr instance)
    {
        public IntPtr Context { get; } = context;
        public IntPtr Request { get; } = request;
        public IntPtr Instance { get; } = instance;
        public bool Withdrawn { get; set; }
        public int Callbacks { get; set; }
    }
}
