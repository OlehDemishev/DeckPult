import AppKit
import ApplicationServices
import Carbon.HIToolbox
import DeckPultProtocol
import Observation

/// Whether macOS refused a key press for want of the permission. The app shows it: the deck only notices that nothing happens.
@MainActor @Observable public final class KeyPermission {
    public static let shared = KeyPermission()
    public private(set) var refused = false

    init() {}

    func note(allowed: Bool) {
        if refused == allowed { refused = !allowed }
    }

    /// Looks again, once a key was refused. macOS does not say when the user changes the permission.
    public func refresh() {
        if refused { note(allowed: MacKeys.allowed) }
    }
}

/// Presses keys on this Mac for decks that are no keyboards (the web deck). macOS allows it only with the Accessibility
/// permission; the first press without it makes macOS ask.
public struct MacKeys: Sendable {
    public static var allowed: Bool { AXIsProcessTrusted() }

    /// Where the events go: to macOS, or to a test.
    private let send: @Sendable (CGEvent) -> Void

    public init(send: @escaping @Sendable (CGEvent) -> Void = { $0.post(tap: .cghidEventTap) }) { self.send = send }

    /// Refuses, and has macOS ask once, while the permission is missing.
    public static func check() async throws {
        let allowed = Self.allowed
        await KeyPermission.shared.note(allowed: allowed)
        guard !allowed else { return }
        await askOnce()
        throw HostActionError.executionFailed("DeckPult is not allowed to press keys (Accessibility)")
    }

    public func press(_ action: DPHidAction) async throws {
        switch action.kind {
        case .hotkey(let hotkey): try await press(hotkey)
        case .text(let text): try await type(text)
        case .media(let key): try await press(key)
        case nil: break
        }
    }

    @MainActor private static var asked = false
    @MainActor private static func askOnce() {
        guard !asked else { return }
        asked = true
        // The value of kAXTrustedCheckOptionPrompt, a global variable that Swift 6 does not let us read.
        AXIsProcessTrustedWithOptions(["AXTrustedCheckOptionPrompt": true] as CFDictionary)
    }

    /// Long enough for applications that look at the keyboard now and then (games, remote desktops).
    private func pause() async throws { try await Task.sleep(for: .milliseconds(8)) }

    private func post(_ key: Int, down: Bool, flags: CGEventFlags) throws {
        guard let event = CGEvent(keyboardEventSource: CGEventSource(stateID: .privateState), virtualKey: CGKeyCode(key), keyDown: down)
        else { throw HostActionError.executionFailed("macOS made no key event") }
        event.flags = flags.union(event.flags.intersection([.maskNumericPad, .maskSecondaryFn]))
        send(event)
    }

    private static let modifiers: [(bit: UInt32, key: Int, flag: CGEventFlags)] = [
        (1, kVK_Control, .maskControl), (2, kVK_Shift, .maskShift), (4, kVK_Option, .maskAlternate), (8, kVK_Command, .maskCommand),
    ]

    private func press(_ hotkey: DPHotkey) async throws {
        let keys = try hotkey.keycodes.map { usage in
            guard let key = Self.virtualKeys[usage] else { throw HostActionError.executionFailed("a Mac has no key for HID usage \(usage)") }
            return key
        }
        let held = Self.modifiers.filter { hotkey.modifiers & $0.bit != 0 }
        var flags: CGEventFlags = []
        for modifier in held {
            flags.insert(modifier.flag)
            try post(modifier.key, down: true, flags: flags)
        }
        for key in keys { try post(key, down: true, flags: flags) }
        // Whatever happens in between, nothing stays pressed.
        try? await pause()
        for key in keys.reversed() { try? post(key, down: false, flags: flags) }
        for modifier in held.reversed() {
            flags.remove(modifier.flag)
            try? post(modifier.key, down: false, flags: flags)
        }
        try await pause()
    }

    /// Characters, not key positions, so the text does not depend on the keyboard layout.
    private func type(_ text: String) async throws {
        for character in text {
            switch character {
            case "\n", "\r\n", "\r": try await tap(kVK_Return)
            case "\t": try await tap(kVK_Tab)
            default:
                let units = Array(String(character).utf16)
                for down in [true, false] {
                    guard let event = CGEvent(keyboardEventSource: CGEventSource(stateID: .privateState), virtualKey: 0, keyDown: down)
                    else { throw HostActionError.executionFailed("macOS made no key event") }
                    event.flags = []
                    event.keyboardSetUnicodeString(stringLength: units.count, unicodeString: units)
                    send(event)
                }
                try await Task.sleep(for: .milliseconds(3))
            }
        }
    }

    private func tap(_ key: Int) async throws {
        try post(key, down: true, flags: [])
        try? await pause()
        try post(key, down: false, flags: [])
        try await pause()
    }

    /// NX_KEYTYPE_* of IOKit's ev_keymap.h.
    private func press(_ media: DPMediaKey) async throws {
        let code: Int
        switch media {
        case .playPause: code = 16
        case .next: code = 17
        case .prev: code = 18
        case .volumeUp: code = 0
        case .volumeDown: code = 1
        case .mute: code = 7
        case .unspecified, .UNRECOGNIZED: return
        }
        for state in [0xA, 0xB] {  // down, up
            let event = NSEvent.otherEvent(
                with: .systemDefined, location: .zero, modifierFlags: .init(rawValue: UInt(state) << 8), timestamp: 0,
                windowNumber: 0, context: nil, subtype: 8, data1: code << 16 | state << 8, data2: -1)
            guard let event = event?.cgEvent else { throw HostActionError.executionFailed("macOS made no key event") }
            send(event)
            try? await pause()
        }
    }

    /// HID usage (keyboard page) -> key code of macOS; both name positions on the keyboard. Keys a Mac does not know
    /// (Pause, Scroll Lock) are missing.
    static let virtualKeys: [UInt32: Int] = {
        var map: [UInt32: Int] = [
            0x28: kVK_Return, 0x29: kVK_Escape, 0x2A: kVK_Delete, 0x2B: kVK_Tab, 0x2C: kVK_Space, 0x2D: kVK_ANSI_Minus,
            0x2E: kVK_ANSI_Equal, 0x2F: kVK_ANSI_LeftBracket, 0x30: kVK_ANSI_RightBracket, 0x31: kVK_ANSI_Backslash,
            0x32: kVK_ANSI_Backslash, 0x33: kVK_ANSI_Semicolon, 0x34: kVK_ANSI_Quote, 0x35: kVK_ANSI_Grave, 0x36: kVK_ANSI_Comma,
            0x37: kVK_ANSI_Period, 0x38: kVK_ANSI_Slash, 0x39: kVK_CapsLock, 0x49: kVK_Help, 0x4A: kVK_Home, 0x4B: kVK_PageUp,
            0x4C: kVK_ForwardDelete, 0x4D: kVK_End, 0x4E: kVK_PageDown, 0x4F: kVK_RightArrow, 0x50: kVK_LeftArrow,
            0x51: kVK_DownArrow, 0x52: kVK_UpArrow, 0x53: kVK_ANSI_KeypadClear, 0x54: kVK_ANSI_KeypadDivide,
            0x55: kVK_ANSI_KeypadMultiply, 0x56: kVK_ANSI_KeypadMinus, 0x57: kVK_ANSI_KeypadPlus, 0x58: kVK_ANSI_KeypadEnter,
            0x59: kVK_ANSI_Keypad1, 0x5A: kVK_ANSI_Keypad2, 0x5B: kVK_ANSI_Keypad3, 0x5C: kVK_ANSI_Keypad4, 0x5D: kVK_ANSI_Keypad5,
            0x5E: kVK_ANSI_Keypad6, 0x5F: kVK_ANSI_Keypad7, 0x60: kVK_ANSI_Keypad8, 0x61: kVK_ANSI_Keypad9, 0x62: kVK_ANSI_Keypad0,
            0x63: kVK_ANSI_KeypadDecimal, 0x64: kVK_ISO_Section, 0x67: kVK_ANSI_KeypadEquals,
            0x68: kVK_F13, 0x69: kVK_F14, 0x6A: kVK_F15, 0x6B: kVK_F16, 0x6C: kVK_F17, 0x6D: kVK_F18, 0x6E: kVK_F19, 0x6F: kVK_F20,
        ]
        let letters = [
            kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F, kVK_ANSI_G, kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J,
            kVK_ANSI_K, kVK_ANSI_L, kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R, kVK_ANSI_S, kVK_ANSI_T,
            kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X, kVK_ANSI_Y, kVK_ANSI_Z,
        ]
        let digits = [
            kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4, kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9, kVK_ANSI_0,
        ]
        let functions = [
            kVK_F1, kVK_F2, kVK_F3, kVK_F4, kVK_F5, kVK_F6, kVK_F7, kVK_F8, kVK_F9, kVK_F10, kVK_F11, kVK_F12,
        ]
        for (first, keys) in [(UInt32(0x04), letters), (0x1E, digits), (0x3A, functions)] {
            for (index, key) in keys.enumerated() { map[first + UInt32(index)] = key }
        }
        return map
    }()
}
