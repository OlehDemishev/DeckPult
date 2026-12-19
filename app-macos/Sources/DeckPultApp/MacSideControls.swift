import AppKit
import AudioToolbox
import CoreAudio
import DeckPultLayouts
import os

/// Volume, mute, screen lock and music state of this Mac for the strips beside a deck's grid.
/// Volume comes from CoreAudio, which also reports changes made elsewhere. Music and Spotify announce every play and
/// pause to all applications, so no permission to control them is needed. A browser announces nothing, so CoreAudio is
/// asked once a second whether one has a sound output open (macOS does not report that change by itself).
@MainActor
final class MacSideControls: SideControls {
    private(set) var state = SideState()
    var onChange: (@MainActor () -> Void)?

    private static let log = Logger(subsystem: "org.deckpult.app", category: "side")
    private static let players = [
        "com.apple.Music": "com.apple.Music.playerInfo",
        "com.spotify.client": "com.spotify.client.PlaybackStateChanged",
    ]
    /// Beginnings of the bundle ids of the processes that play a browser's sound. The first is Safari's, and that of web
    /// views in other applications.
    private static let browsers = [
        "com.apple.WebKit.GPU", "com.google.Chrome", "org.chromium.Chromium", "com.microsoft.edgemac", "com.brave.Browser",
        "com.vivaldi.Vivaldi", "com.operasoftware.Opera", "company.thebrowser.", "org.mozilla.",
    ]
    /// A turn that follows within this time goes on from the level last asked for: some outputs round to coarse steps,
    /// and small turns would then get lost.
    private static let turnPause: Duration = .seconds(1)

    private var device = AudioObjectID(kAudioObjectUnknown)
    private var listener: AudioObjectPropertyListenerBlock?
    private var turn: (percent: Int, at: ContinuousClock.Instant)?
    private var media = MediaTracker()
    private var tokens: [(center: NotificationCenter, token: any NSObjectProtocol)] = []
    private var pauseTask: Task<Void, Never>?
    private var browserTask: Task<Void, Never>?
    private var tickTask: Task<Void, Never>?
    /// The sound of the Mac's own volume keys; nil where this macOS has none.
    private lazy var tickSound = NSSound(
        contentsOfFile: "/System/Library/LoginPlugins/BezelServices.loginPlugin/Contents/Resources/volume.aiff", byReference: true)

    func start() {
        guard listener == nil else { return }
        let block: AudioObjectPropertyListenerBlock = { [weak self] _, _ in
            MainActor.assumeIsolated { self?.audioChanged() }
        }
        listener = block
        var address = Self.defaultOutput
        AudioObjectAddPropertyListenerBlock(AudioObjectID(kAudioObjectSystemObject), &address, .main, block)
        audioChanged()

        let announcements = DistributedNotificationCenter.default()
        for (player, name) in Self.players {
            tokens.append((announcements, announcements.addObserver(forName: .init(name), object: nil, queue: .main) {
                [weak self] note in
                let playerState = note.userInfo?["Player State"] as? String
                MainActor.assumeIsolated { self?.mediaChanged(player, playerState) }
            }))
        }
        let workspace = NSWorkspace.shared.notificationCenter
        tokens.append((workspace, workspace.addObserver(forName: NSWorkspace.didTerminateApplicationNotification, object: nil,
                                                        queue: .main) { [weak self] note in
            let app = note.userInfo?[NSWorkspace.applicationUserInfoKey] as? NSRunningApplication
            guard let id = app?.bundleIdentifier else { return }
            MainActor.assumeIsolated {
                if Self.players[id] != nil { self?.mediaChanged(id, nil) }
            }
        }))
        browserTask = Task { [weak self] in
            while !Task.isCancelled {
                self?.checkBrowsers()
                try? await Task.sleep(for: .seconds(1), tolerance: .milliseconds(200))
            }
        }
    }

    func stop() {
        guard let listener else { return }
        var address = Self.defaultOutput
        AudioObjectRemovePropertyListenerBlock(AudioObjectID(kAudioObjectSystemObject), &address, .main, listener)
        watch(AudioObjectID(kAudioObjectUnknown))
        self.listener = nil
        for (center, token) in tokens { center.removeObserver(token) }
        tokens.removeAll()
        pauseTask?.cancel()
        browserTask?.cancel()
        tickTask?.cancel()
    }

    // MARK: - SideControls

    func changeVolume(byPercent delta: Int) throws {
        guard let volume = state.volume else { throw HostActionError.executionFailed("this output has no volume control") }
        var from = Int((volume * 100).rounded())
        if let turn, ContinuousClock.now - turn.at < Self.turnPause { from = turn.percent }
        let percent = max(0, min(100, from + delta))
        turn = (percent, .now)
        if state.muted { try set(Self.mute, UInt32(0)) }
        try set(Self.volume, Float32(percent) / 100)
        audioChanged()
        tick()
    }

    func toggleMute() throws {
        try set(Self.mute, UInt32(state.muted ? 0 : 1))
        audioChanged()
        if !state.muted { tick() }
    }

    /// Once the finger rests, as after the volume keys, and only if "Play feedback when volume is changed" is on in the
    /// Sound settings. Without it a turn cannot be noticed while nothing plays: macOS shows its volume picture for keys only.
    private func tick() {
        tickTask?.cancel()
        tickTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(200))
            guard !Task.isCancelled, UserDefaults.standard.integer(forKey: "com.apple.sound.beep.feedback") == 1 else { return }
            self?.tickSound?.stop()
            self?.tickSound?.play()
        }
    }

    /// There is no public call for it. This one is what the Lock Screen menu item uses; it needs no permission.
    func lockScreen() throws {
        typealias Lock = @convention(c) () -> Int32
        guard let login = dlopen("/System/Library/PrivateFrameworks/login.framework/Versions/Current/login", RTLD_LAZY),
              let symbol = dlsym(login, "SACLockScreenImmediate")
        else { throw HostActionError.executionFailed("cannot lock the screen on this macOS") }
        let result = unsafeBitCast(symbol, to: Lock.self)()
        guard result == 0 else { throw HostActionError.executionFailed("locking the screen failed (\(result))") }
    }

    // MARK: - Music

    private func mediaChanged(_ player: String, _ playerState: String?) {
        media.update(player: player, playerState: playerState)
        publishMedia()
    }

    private func checkBrowsers() {
        var sounding = Set<String>()
        for process in Self.processes() {
            guard Self.get(process, Self.runningOutput, UInt32(0)) == 1, let id = Self.bundleId(of: process),
                  let browser = Self.browsers.first(where: { id.hasPrefix($0) }) else { continue }
            // With the microphone on too it is a call, and the music keys would be of no use.
            if Self.get(process, Self.runningInput, UInt32(0)) != 1 { sounding.insert(browser) }
        }
        if media.update(sounding: sounding) { publishMedia() }
    }

    private func publishMedia() {
        publish { $0.media = self.media.media() }
        Self.log.info("music: \(self.state.media.rawValue, privacy: .public)")
        pauseTask?.cancel()
        guard state.media == .paused else { return }
        pauseTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(MediaTracker.pausedFor + 1))
            guard !Task.isCancelled, let self else { return }
            self.publish { $0.media = self.media.media() }
        }
    }

    private func publish(_ change: (inout SideState) -> Void) {
        var next = state
        change(&next)
        guard next != state else { return }
        state = next
        onChange?()
    }

    // MARK: - CoreAudio

    private static let defaultOutput = AudioObjectPropertyAddress(
        mSelector: kAudioHardwarePropertyDefaultOutputDevice, mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain)
    private static let volume = AudioObjectPropertyAddress(
        mSelector: kAudioHardwareServiceDeviceProperty_VirtualMainVolume, mScope: kAudioDevicePropertyScopeOutput,
        mElement: kAudioObjectPropertyElementMain)
    private static let mute = AudioObjectPropertyAddress(
        mSelector: kAudioDevicePropertyMute, mScope: kAudioDevicePropertyScopeOutput,
        mElement: kAudioObjectPropertyElementMain)

    private static let runningOutput = AudioObjectPropertyAddress(
        mSelector: kAudioProcessPropertyIsRunningOutput, mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain)
    private static let runningInput = AudioObjectPropertyAddress(
        mSelector: kAudioProcessPropertyIsRunningInput, mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain)

    /// The processes that use sound; none on a macOS that does not list them.
    private static func processes() -> [AudioObjectID] {
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioHardwarePropertyProcessObjectList, mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain)
        let system = AudioObjectID(kAudioObjectSystemObject)
        var size = UInt32(0)
        guard AudioObjectGetPropertyDataSize(system, &address, 0, nil, &size) == noErr else { return [] }
        var list = [AudioObjectID](repeating: 0, count: Int(size) / MemoryLayout<AudioObjectID>.size)
        guard AudioObjectGetPropertyData(system, &address, 0, nil, &size, &list) == noErr else { return [] }
        return Array(list.prefix(Int(size) / MemoryLayout<AudioObjectID>.size))
    }

    private static func bundleId(of process: AudioObjectID) -> String? {
        var address = AudioObjectPropertyAddress(
            mSelector: kAudioProcessPropertyBundleID, mScope: kAudioObjectPropertyScopeGlobal,
            mElement: kAudioObjectPropertyElementMain)
        var id: Unmanaged<CFString>?
        var size = UInt32(MemoryLayout<Unmanaged<CFString>?>.size)
        guard AudioObjectGetPropertyData(process, &address, 0, nil, &size, &id) == noErr else { return nil }
        return id?.takeRetainedValue() as String?
    }

    private func audioChanged() {
        let output = Self.get(AudioObjectID(kAudioObjectSystemObject), Self.defaultOutput, AudioObjectID(kAudioObjectUnknown))
        if let output, output != device { watch(output) }
        let volume = settable(Self.volume) ? Self.get(device, Self.volume, Float32(0)) : nil
        let muted = Self.get(device, Self.mute, UInt32(0)) ?? 0
        publish {
            $0.volume = volume
            $0.muted = muted != 0
        }
    }

    /// Follows volume and mute of `next` instead of the previous output.
    private func watch(_ next: AudioObjectID) {
        guard let listener else { return }
        for (object, add) in [(device, false), (next, true)] where object != kAudioObjectUnknown {
            for var address in [Self.volume, Self.mute] where AudioObjectHasProperty(object, &address) {
                if add {
                    AudioObjectAddPropertyListenerBlock(object, &address, .main, listener)
                } else {
                    AudioObjectRemovePropertyListenerBlock(object, &address, .main, listener)
                }
            }
        }
        device = next
        turn = nil
    }

    private func settable(_ property: AudioObjectPropertyAddress) -> Bool {
        var address = property
        var can = DarwinBoolean(false)
        return AudioObjectHasProperty(device, &address)
            && AudioObjectIsPropertySettable(device, &address, &can) == noErr && can.boolValue
    }

    private static func get<T: BitwiseCopyable>(_ object: AudioObjectID, _ property: AudioObjectPropertyAddress, _ initial: T) -> T? {
        var address = property
        var value = initial
        var size = UInt32(MemoryLayout<T>.size)
        guard AudioObjectHasProperty(object, &address) else { return nil }
        return AudioObjectGetPropertyData(object, &address, 0, nil, &size, &value) == noErr ? value : nil
    }

    private func set<T: BitwiseCopyable>(_ property: AudioObjectPropertyAddress, _ value: T) throws {
        guard settable(property) else { throw HostActionError.executionFailed("this output does not allow it") }
        var address = property
        var value = value
        let status = AudioObjectSetPropertyData(device, &address, 0, nil, UInt32(MemoryLayout<T>.size), &value)
        guard status == noErr else { throw HostActionError.executionFailed("CoreAudio error \(status)") }
    }
}
