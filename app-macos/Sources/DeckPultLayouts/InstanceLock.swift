import Darwin
import Foundation

/// Makes sure that one copy of the app works with a data folder. Two copies would overwrite each other's files, fight
/// over the decks' links and start the plugins twice.
public final class InstanceLock: Sendable {
    public enum Outcome: Sendable {
        case acquired(InstanceLock)
        case heldByOther
        /// The lock file cannot be used (errno). Not a reason to refuse to start.
        case unavailable(Int32)
    }

    private let descriptor: Int32

    private init(descriptor: Int32) { self.descriptor = descriptor }

    /// Holds the lock until the object goes away or the process ends, however it ends.
    public static func acquire(in folder: URL) -> Outcome {
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        // Close-on-exec: a program the app starts must not keep the lock when the app is gone.
        let descriptor = open(folder.appending(path: "app.lock").path, O_RDWR | O_CREAT | O_CLOEXEC, 0o600)
        guard descriptor >= 0 else { return .unavailable(errno) }
        if flock(descriptor, LOCK_EX | LOCK_NB) == 0 { return .acquired(InstanceLock(descriptor: descriptor)) }
        let error = errno
        close(descriptor)
        return error == EWOULDBLOCK ? .heldByOther : .unavailable(error)
    }

    deinit { close(descriptor) }
}
