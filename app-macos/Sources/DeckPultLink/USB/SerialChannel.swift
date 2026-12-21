import Darwin
import Foundation

/// An open serial port to a deck, carrying framed envelopes and the deck's log text (docs/LINK.md, "USB").
///
/// Opening:
/// - `O_NONBLOCK` so that neither `open` nor any read or write can block; `O_NOCTTY` so the port never becomes a
///   controlling terminal.
/// - `TIOCEXCL`, and a non-blocking `flock` that tools such as esptool/pyserial (`exclusive=True`) also take, so
///   nobody else opens the port while the app holds it and the app never opens a port someone else holds (`busy`).
/// - Raw 8N1, no flow control, `CLOCAL`, and **`HUPCL` cleared**: with `HUPCL` the last `close` drops DTR and RTS,
///   which is a line change the chip may take as a reset request. Without it the lines stay as they are on close.
/// - DTR and RTS asserted together in one `TIOCMBIS` call and never touched again. macOS already raises both when
///   the port opens; the call makes sure, without passing through a state where only one of them is set.
///
/// Closing flushes unsent output first (`tcflush`), so `close` never waits for a deck that is gone.
/// All I/O happens on the channel's own queue; nothing here blocks the caller.
public final class SerialChannel: LinkChannel, @unchecked Sendable {
    public let kind = LinkKind.usb
    public let name: String
    public let path: String

    /// Unsent output above this means the deck stopped reading; the link is closed.
    static let maxPendingOutput = 256 * 1024

    private let queue: DispatchQueue
    private let fd: Int32
    private var readSource: DispatchSourceRead?
    private var writeSource: DispatchSourceWrite?
    private var writeSourceActive = false
    private var pending = Data()
    private var decoder = SerialFrameDecoder()
    private var continuation: AsyncStream<ChannelEvent>.Continuation?
    private var closed = false
    private let onClosed: @Sendable (CloseReason) -> Void

    public enum OpenError: Error, Sendable, Equatable {
        /// Someone else holds the port; try again later.
        case busy
        /// The port is gone or cannot be used.
        case failed(errno: Int32)
    }

    /// Opens and configures the port on a background queue.
    /// - Parameter onClosed: runs once, on the channel's queue, when the channel ends.
    public static func open(
        path: String, onClosed: @escaping @Sendable (CloseReason) -> Void = { _ in }
    ) async -> Result<(SerialChannel, AsyncStream<ChannelEvent>), OpenError> {
        let queue = DispatchQueue(label: "org.deckpult.usb.\((path as NSString).lastPathComponent)")
        let result: Result<Int32, OpenError> = await withCheckedContinuation { continuation in
            queue.async { continuation.resume(returning: openAndConfigure(path)) }
        }
        let fd: Int32
        switch result {
        case .success(let descriptor): fd = descriptor
        case .failure(let error): return .failure(error)
        }
        let (stream, events) = AsyncStream.makeStream(of: ChannelEvent.self)
        let channel = SerialChannel(path: path, fd: fd, queue: queue, events: events, onClosed: onClosed)
        queue.async { channel.startReading() }
        return .success((channel, stream))
    }

    private init(path: String, fd: Int32, queue: DispatchQueue, events: AsyncStream<ChannelEvent>.Continuation,
                 onClosed: @escaping @Sendable (CloseReason) -> Void) {
        self.path = path
        self.name = (path as NSString).lastPathComponent
        self.fd = fd
        self.queue = queue
        self.continuation = events
        self.onClosed = onClosed
    }

    static func openAndConfigure(_ path: String) -> Result<Int32, OpenError> {
        let fd = Darwin.open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC)
        guard fd >= 0 else {
            let error = errno
            return .failure(error == EBUSY || error == EAGAIN ? .busy : .failed(errno: error))
        }
        func fail(_ error: OpenError) -> Result<Int32, OpenError> {
            Darwin.close(fd)
            return .failure(error)
        }
        if flock(fd, LOCK_EX | LOCK_NB) != 0 {
            return fail(errno == EWOULDBLOCK ? .busy : .failed(errno: errno))
        }
        guard ioctl(fd, TIOCEXCL) == 0 else { return fail(.failed(errno: errno)) }

        var options = termios()
        guard tcgetattr(fd, &options) == 0 else { return fail(.failed(errno: errno)) }
        cfmakeraw(&options)
        options.c_cflag |= tcflag_t(CLOCAL | CREAD | CS8)
        options.c_cflag &= ~tcflag_t(HUPCL | CRTSCTS | PARENB | CSTOPB)
        options.c_iflag &= ~tcflag_t(IXON | IXOFF | IXANY)
        cfsetspeed(&options, speed_t(B115200))  // ignored by USB CDC, required by the termios API
        guard tcsetattr(fd, TCSANOW, &options) == 0 else { return fail(.failed(errno: errno)) }

        var lines: Int32 = TIOCM_DTR | TIOCM_RTS
        if ioctl(fd, TIOCMBIS, &lines) != 0 {
            // Pseudo terminals (tests) have no modem lines; a real USB CDC port does.
            Log.usb.notice("\((path as NSString).lastPathComponent, privacy: .public): cannot assert DTR/RTS (errno \(errno))")
        }
        tcflush(fd, TCIOFLUSH)
        return .success(fd)
    }

    // MARK: LinkChannel

    public func send(_ envelope: Data) {
        let frame = SerialFrame.encode(envelope)
        queue.async { [self] in
            guard !closed else { return }
            pending.append(frame)
            if pending.count > Self.maxPendingOutput {
                Log.usb.error("\(self.name, privacy: .public): deck stopped reading")
                return finish(.transportClosed)
            }
            flush()
        }
    }

    public func close(_ reason: CloseReason) {
        queue.async { [self] in finish(reason) }
    }

    // MARK: I/O on the queue

    private func startReading() {
        guard !closed else { return }
        let source = DispatchSource.makeReadSource(fileDescriptor: fd, queue: queue)
        source.setEventHandler { [weak self] in self?.readAvailable() }
        readSource = source
        source.resume()
    }

    private func readAvailable() {
        var buffer = [UInt8](repeating: 0, count: 4096)
        while !closed {
            let count = Darwin.read(fd, &buffer, buffer.count)
            if count > 0 {
                for output in decoder.feed(buffer[..<count]) {
                    switch output {
                    case .envelope(let envelope):
                        continuation?.yield(.envelope(envelope))
                    case .log(let text):
                        for line in Self.lines(text) { continuation?.yield(.log(line)) }
                    }
                }
                continue
            }
            if count < 0, errno == EAGAIN || errno == EINTR { return }
            // 0 = end of file, other errors (ENXIO) = the device is gone.
            return finish(.transportClosed)
        }
    }

    private func flush() {
        while !pending.isEmpty {
            let written = pending.withUnsafeBytes { Darwin.write(fd, $0.baseAddress, $0.count) }
            if written > 0 {
                pending.removeFirst(written)
                continue
            }
            if written < 0, errno == EAGAIN || errno == EINTR {
                waitUntilWritable()
                return
            }
            return finish(.transportClosed)
        }
        pending = Data()
        if writeSourceActive {
            writeSource?.suspend()
            writeSourceActive = false
        }
    }

    private func waitUntilWritable() {
        if writeSource == nil {
            let source = DispatchSource.makeWriteSource(fileDescriptor: fd, queue: queue)
            source.setEventHandler { [weak self] in self?.flush() }
            writeSource = source
        }
        if !writeSourceActive {
            writeSource?.resume()
            writeSourceActive = true
        }
    }

    private func finish(_ reason: CloseReason) {
        guard !closed else { return }
        closed = true
        pending = Data()
        tcflush(fd, TCIOFLUSH)  // never wait for output a gone deck will not read
        let fd = self.fd
        // The descriptor is closed once both sources are cancelled.
        let group = DispatchGroup()
        for source in [readSource as DispatchSourceProtocol?, writeSource] {
            guard let source else { continue }
            group.enter()
            source.setCancelHandler { group.leave() }
            if source === writeSource, !writeSourceActive { source.resume() }  // a suspended source cannot be cancelled
            source.cancel()
        }
        readSource = nil
        writeSource = nil
        group.notify(queue: queue) { Darwin.close(fd) }
        continuation?.yield(.closed(reason))
        continuation?.finish()
        continuation = nil
        onClosed(reason)
    }

    /// Log text as lines, without control characters; long runs are cut.
    static func lines(_ data: Data) -> [String] {
        // Split on scalars: "\r\n" is a single Character in Swift.
        String(decoding: data, as: UTF8.self).unicodeScalars
            .split(whereSeparator: { $0 == "\n" || $0 == "\r" })
            .map { line in
                var cleaned = String.UnicodeScalarView()
                cleaned.append(contentsOf: line.lazy.filter { $0.value >= 0x20 || $0 == "\t" }.prefix(512))
                return String(cleaned)
            }
            .filter { !$0.isEmpty }
    }
}
