import Foundation
import IOKit
import IOKit.serial

/// Watches serial ports appear and disappear (IOKit notifications) and reports those of USB devices with
/// Espressif's vendor ID (0x303A) only. Other serial ports belong to other devices and are never touched.
public final class USBSerialMonitor: @unchecked Sendable {
    public static let espressifVendorID = 0x303A
    static let wchVendorID = 0x1A86

    public enum Event: Sendable, Equatable {
        /// A port appeared. `id` is the IORegistry entry ID: a new one each time the device is plugged in.
        case appeared(id: UInt64, path: String)
        case disappeared(id: UInt64)
    }

    private let queue = DispatchQueue(label: "org.deckpult.usb.monitor")
    private var port: IONotificationPortRef?
    private var iterators: [io_iterator_t] = []
    private var continuation: AsyncStream<Event>.Continuation?

    public init() {}

    deinit {
        for iterator in iterators { IOObjectRelease(iterator) }
        if let port { IONotificationPortDestroy(port) }
    }

    /// Starts watching. Ports that are already there are reported first.
    public func events() -> AsyncStream<Event> {
        let (stream, continuation) = AsyncStream.makeStream(of: Event.self)
        queue.async { [self] in
            self.continuation = continuation
            start()
        }
        return stream
    }

    private func start() {
        guard let port = IONotificationPortCreate(kIOMainPortDefault) else {
            Log.usb.error("cannot create an IOKit notification port")
            return
        }
        self.port = port
        IONotificationPortSetDispatchQueue(port, queue)
        let refcon = Unmanaged.passUnretained(self).toOpaque()

        for (type, appeared) in [(kIOFirstMatchNotification, true), (kIOTerminatedNotification, false)] {
            guard let matching = IOServiceMatching(kIOSerialBSDServiceValue) else { continue }
            var iterator: io_iterator_t = 0
            let callback: IOServiceMatchingCallback = appeared
                ? { refcon, iterator in USBSerialMonitor.from(refcon).drain(iterator, appeared: true) }
                : { refcon, iterator in USBSerialMonitor.from(refcon).drain(iterator, appeared: false) }
            let result = IOServiceAddMatchingNotification(port, type, matching, callback, refcon, &iterator)
            guard result == KERN_SUCCESS else {
                Log.usb.error("IOServiceAddMatchingNotification failed: \(result)")
                continue
            }
            iterators.append(iterator)
            drain(iterator, appeared: appeared)  // reports existing ports and arms the notification
        }
    }

    private static func from(_ refcon: UnsafeMutableRawPointer?) -> USBSerialMonitor {
        Unmanaged<USBSerialMonitor>.fromOpaque(refcon!).takeUnretainedValue()
    }

    private func drain(_ iterator: io_iterator_t, appeared: Bool) {
        while case let service = IOIteratorNext(iterator), service != 0 {
            defer { IOObjectRelease(service) }
            var entryID: UInt64 = 0
            guard IORegistryEntryGetRegistryEntryID(service, &entryID) == KERN_SUCCESS else { continue }
            if !appeared {
                continuation?.yield(.disappeared(id: entryID))
                continue
            }
            guard Self.vendorID(of: service) == Self.espressifVendorID,
                  let path = IORegistryEntryCreateCFProperty(service, kIOCalloutDeviceKey as CFString, kCFAllocatorDefault, 0)?
                      .takeRetainedValue() as? String,
                  path.hasPrefix("/dev/cu.")
            else { continue }
            continuation?.yield(.appeared(id: entryID, path: path))
        }
    }

    /// The ports that a new board can be on now: Espressif's own USB, or a WCH serial chip (the 7B's connector UART1).
    public static func boardPorts() -> [String] {
        var iterator: io_iterator_t = 0
        guard let matching = IOServiceMatching(kIOSerialBSDServiceValue),
              IOServiceGetMatchingServices(kIOMainPortDefault, matching, &iterator) == KERN_SUCCESS else { return [] }
        defer { IOObjectRelease(iterator) }
        var paths: [String] = []
        while case let service = IOIteratorNext(iterator), service != 0 {
            defer { IOObjectRelease(service) }
            guard let vendor = vendorID(of: service), [espressifVendorID, wchVendorID].contains(vendor),
                  let path = IORegistryEntryCreateCFProperty(service, kIOCalloutDeviceKey as CFString, kCFAllocatorDefault, 0)?
                      .takeRetainedValue() as? String
            else { continue }
            paths.append(path)
        }
        return paths.sorted()
    }

    /// `idVendor` of the USB device above the serial service, if there is one.
    private static func vendorID(of service: io_object_t) -> Int? {
        let value = IORegistryEntrySearchCFProperty(
            service, kIOServicePlane, "idVendor" as CFString, kCFAllocatorDefault,
            IOOptionBits(kIORegistryIterateRecursively | kIORegistryIterateParents))
        return (value as? NSNumber)?.intValue
    }
}
