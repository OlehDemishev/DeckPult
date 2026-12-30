import Darwin
import Foundation

/// Runs a program to its end and returns what it printed, without ever waiting on it for longer than asked.
///
/// - The pipe is emptied while the program runs. A pipe holds 64 KB; a program that prints more stops until somebody
///   reads, and would never end if the output were only read afterwards.
/// - The result comes when the program itself ends, not when its output closes: a background child it leaves behind
///   (`server &`) keeps the pipe open for as long as it lives.
public enum ProcessRunner {
    public struct Output: Sendable {
        public var status: Int32
        /// The first `maxOutput` bytes; the rest is read and dropped.
        public var data: Data
        public var text: String { String(decoding: data, as: UTF8.self) }
    }

    public enum Failure: Error, Sendable, Equatable, CustomStringConvertible {
        case launch(String)
        case timedOut

        public var description: String {
            switch self {
            case .launch(let detail): "cannot start: \(detail)"
            case .timedOut: "timed out"
            }
        }
    }

    /// - Parameters:
    ///   - capture: false discards the output.
    ///   - environment: nil passes on the app's own.
    ///   - mergeErrors: error output counts as output.
    ///   - onOutput: gets every piece as it arrives, on a private queue.
    ///   - timeout: ends the program and everything it started, and throws `timedOut`. nil waits for as long as it takes.
    public static func run(_ executable: URL, _ arguments: [String], workingDir: URL? = nil, capture: Bool = true,
                           environment: [String: String]? = nil, mergeErrors: Bool = false,
                           timeout: Duration?, maxOutput: Int = 64 * 1024,
                           onOutput: (@Sendable (Data) -> Void)? = nil) async throws -> Output {
        try await withCheckedThrowingContinuation { continuation in
            Job(maxOutput: maxOutput, onOutput: onOutput, continuation: continuation)
                .start(executable, arguments, workingDir: workingDir, capture: capture, environment: environment,
                       mergeErrors: mergeErrors, timeout: timeout)
        }
    }

    /// One run. Everything after `start` happens on `queue`; the job lives until the program ended.
    private final class Job: @unchecked Sendable {
        private let queue = DispatchQueue(label: "org.deckpult.process")
        private let process = Process()
        private let pipe = Pipe()
        private let maxOutput: Int
        private let onOutput: (@Sendable (Data) -> Void)?
        private var source: (any DispatchSourceRead)?
        private var data = Data()
        private var continuation: CheckedContinuation<Output, any Error>?

        init(maxOutput: Int, onOutput: (@Sendable (Data) -> Void)?, continuation: CheckedContinuation<Output, any Error>) {
            self.maxOutput = maxOutput
            self.onOutput = onOutput
            self.continuation = continuation
        }

        func start(_ executable: URL, _ arguments: [String], workingDir: URL?, capture: Bool, environment: [String: String]?,
                   mergeErrors: Bool, timeout: Duration?) {
            process.executableURL = executable
            process.arguments = arguments
            if let workingDir { process.currentDirectoryURL = workingDir }
            process.standardInput = FileHandle.nullDevice
            process.standardOutput = capture ? pipe : FileHandle.nullDevice
            process.standardError = capture && mergeErrors ? pipe : FileHandle.nullDevice
            if let environment { process.environment = environment }
            process.terminationHandler = { _ in self.queue.async { self.ended() } }
            queue.async {
                if capture { self.startReading() }
                do {
                    try self.process.run()
                } catch {
                    self.finish(.failure(Failure.launch(error.localizedDescription)))
                    return
                }
                if let timeout {
                    self.queue.asyncAfter(deadline: .now() + .init(timeout)) { self.expire() }
                }
            }
        }

        private func startReading() {
            let fd = pipe.fileHandleForReading.fileDescriptor
            _ = fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK)
            let source = DispatchSource.makeReadSource(fileDescriptor: fd, queue: queue)
            source.setEventHandler { self.drain() }
            // Keeps the descriptor open until the source is done with it.
            source.setCancelHandler { [pipe] in try? pipe.fileHandleForReading.close() }
            source.resume()
            self.source = source
        }

        /// Reads what is there. Bounded per call, so that endless output cannot keep the timeout from running.
        private func drain() {
            guard source != nil else { return }
            var buffer = [UInt8](repeating: 0, count: 64 * 1024)
            for _ in 0..<16 {
                let count = read(pipe.fileHandleForReading.fileDescriptor, &buffer, buffer.count)
                if count > 0 {
                    onOutput?(Data(buffer.prefix(count)))
                    data.append(contentsOf: buffer.prefix(min(count, maxOutput - data.count)))
                } else {
                    if count == 0 { stopReading() }
                    return
                }
            }
        }

        private func stopReading() {
            source?.cancel()
            source = nil
        }

        private func ended() {
            drain()
            finish(.success(Output(status: process.terminationStatus, data: data)))
        }

        private func expire() {
            guard continuation != nil else { return }
            // Foundation starts every program as the leader of its own process group: this reaches its children too.
            let group = process.processIdentifier
            kill(-group, SIGTERM)
            queue.asyncAfter(deadline: .now() + 1) { if self.process.isRunning { kill(-group, SIGKILL) } }
            finish(.failure(Failure.timedOut))
        }

        private func finish(_ result: Result<Output, any Error>) {
            stopReading()
            continuation?.resume(with: result)
            continuation = nil
        }
    }
}

private extension DispatchTimeInterval {
    init(_ duration: Duration) {
        let (seconds, attoseconds) = duration.components
        self = .milliseconds(Int(seconds) * 1000 + Int(attoseconds / 1_000_000_000_000_000))
    }
}
