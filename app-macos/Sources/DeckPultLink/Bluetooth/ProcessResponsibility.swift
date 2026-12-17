import Darwin
import Foundation

/// macOS privacy checks (TCC) judge a process by its *responsible* process: an app started from Finder is responsible
/// for itself, but a bare executable started from a shell (`swift run`) is attributed to the terminal app that runs the
/// shell (Terminal, an IDE, an agent). If that app has no `NSBluetoothAlwaysUsageDescription`, the system ends the
/// process as soon as it uses CoreBluetooth, whatever the executable's own Info.plist says (Terminal.app has none).
///
/// The fix is what terminals and IDEs do for the programs they start: run with responsibility disclaimed, so the
/// process is responsible for itself and macOS reads its own (embedded) Info.plist and asks for permission in its
/// name. The system has no public API for this; the functions are looked up at run time, and when they are missing
/// the app simply leaves Bluetooth off.
public enum ProcessResponsibility {
    /// Set in the relaunched process, so that a failed attempt never loops.
    static let relaunchedVariable = "DECKPULT_OWN_RESPONSIBILITY"

    private typealias ResponsibleForPid = @convention(c) (pid_t) -> pid_t
    private typealias SetDisclaim = @convention(c) (UnsafeMutablePointer<posix_spawnattr_t?>, Int32) -> Int32

    private static func symbol(_ name: String) -> UnsafeMutableRawPointer? {
        dlsym(UnsafeMutableRawPointer(bitPattern: -2), name)  // RTLD_DEFAULT
    }

    /// Whether this process is responsible for itself; `nil` when the system offers no way to ask.
    public static var isOwnResponsibleProcess: Bool? {
        guard let function = symbol("responsibility_get_pid_responsible_for_pid") else { return nil }
        let responsible = unsafeBitCast(function, to: ResponsibleForPid.self)(getpid())
        return responsible == getpid()
    }

    /// Whether macOS will judge this process by its own Info.plist when it uses CoreBluetooth.
    public static var privacyChecksUseOwnInfoPlist: Bool {
        isOwnResponsibleProcess ?? (Bundle.main.bundleURL.pathExtension == "app")
    }

    /// If this process is attributed to another one, replaces it with a fresh copy of itself (same pid, arguments,
    /// environment and terminal) that is responsible for itself. Returns only if nothing needed to be done or the
    /// attempt failed. Call first thing in `main`, before any other work.
    public static func becomeOwnResponsibleProcessIfNeeded() {
        guard isOwnResponsibleProcess == false,
              ProcessInfo.processInfo.environment[relaunchedVariable] == nil,
              let disclaim = symbol("responsibility_spawnattrs_setdisclaim"),
              let executable = Bundle.main.executablePath
        else { return }

        var attributes: posix_spawnattr_t?
        guard posix_spawnattr_init(&attributes) == 0 else { return }
        defer { posix_spawnattr_destroy(&attributes) }
        guard unsafeBitCast(disclaim, to: SetDisclaim.self)(&attributes, 1) == 0,
              posix_spawnattr_setflags(&attributes, Int16(POSIX_SPAWN_SETEXEC)) == 0
        else { return }

        var environment = ProcessInfo.processInfo.environment
        environment[relaunchedVariable] = "1"
        let arguments = [executable] + CommandLine.arguments.dropFirst()
        let argv = arguments.map { strdup($0) } + [nil]
        let envp = environment.map { strdup("\($0.key)=\($0.value)") } + [nil]
        defer { (argv + envp).forEach { free($0) } }
        // With POSIX_SPAWN_SETEXEC this only returns on failure.
        let result = posix_spawn(nil, executable, nil, &attributes, argv, envp)
        Log.bluetooth.error("cannot relaunch as own responsible process (error \(result)); Bluetooth stays off")
    }
}
