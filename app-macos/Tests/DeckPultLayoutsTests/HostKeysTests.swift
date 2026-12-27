import AppKit
import Carbon.HIToolbox
import DeckPultProtocol
import Foundation
import Testing
import os

@testable import DeckPultLayouts
@testable import DeckPultLink

private final class KeyRecorder: HostActionExecutor, @unchecked Sendable {
    let texts = OSAllocatedUnfairLock(initialState: [String]())
    func openApp(_ app: String, approved: Bool) async throws {}
    func appNeedsApproval(_ app: String) async -> Bool { false }
    func openURL(_ url: URL) async throws {}
    func runShell(_ command: String, workingDir: String?) async throws {}
    func runShellOutput(_ command: String, workingDir: String?) async throws -> String { "" }
    func press(_ action: DPHidAction) async throws { texts.withLock { $0.append(action.text) } }
}

/// Keys of a deck that is no keyboard itself, the web deck (D-090).
@MainActor
@Suite(.timeLimit(.minutes(1))) struct HostKeysTests {
    private func text(_ value: String) -> DPHidAction { .with { $0.text = value } }

    /// Sends a page to a fake deck, delivers the presses and returns what was typed.
    private func typed(usbHid: Bool, presses: [String], expected: Int) async throws -> (texts: [String], toggles: [Bool]) {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let recorder = KeyRecorder()
        let engine = ActionEngine(store: HostActionStore(root: root), registry: registry, executor: recorder) { _ in }
        engine.start()
        defer { engine.stop() }
        let channel = RecordingChannel()
        let id = try #require(registry.adopt(channel, events: channel.events, opening: .deckSendsHello))
        var seq: UInt32 = 0
        func deliver(_ body: DPEnvelope.OneOf_Body) throws {
            seq += 1
            registry.handle(.envelope(try DPEnvelope.with { $0.seq = seq; $0.body = body }.serializedData()), from: id)
        }
        try deliver(.hello(.with {
            $0.protocolVersion = DeckPultProtocol.version
            $0.deviceID = "dp-02aabbccddee"
            $0.boardID = "web-deck"
            $0.capabilities = .with { $0.usbHid = usbHid; $0.wifi = true }
        }))
        let page = DPPage.with {
            $0.pageID = "home"
            $0.tiles = [
                .with { $0.keyID = "k"; $0.kind = .hid; $0.hidActions = [text("a"), text("b")]; $0.delaysMs = [5] },
                .with { $0.keyID = "t"; $0.kind = .toggle; $0.hidActions = [text("on")]; $0.toggleOn = .with { $0.hidActions = [text("off")] } },
            ]
            $0.swipes = [.with { $0.direction = .up; $0.action = .hid; $0.hidActions = [text("up")] }]
        }
        for body: DPEnvelope.OneOf_Body in [
            .layoutBegin(.with { $0.revision = 1; $0.pageCount = 1 }), .layoutPage(.with { $0.revision = 1; $0.page = page }),
            .layoutCommit(.with { $0.revision = 1 }),
        ] { _ = try registry.send(body, to: "dp-02aabbccddee") }
        for key in presses {
            for press in [DPPressType.down, .up] {
                try deliver(.keyEvent(.with { $0.pageID = "home"; $0.keyID = key; $0.press = press }))
            }
        }
        _ = await eventually(timeout: expected == 0 ? .milliseconds(200) : .seconds(20)) {
            expected > 0 && recorder.texts.withLock { $0.count } >= expected
        }
        return (recorder.texts.withLock { $0 }, channel.toggles)
    }

    @Test func typesTilesTogglesAndSwipesInOrder() async throws {
        let result = try await typed(usbHid: false, presses: ["k", "t", "t", "swipe_up", "unknown"], expected: 5)
        #expect(result.texts == ["a", "b", "on", "off", "up"])
        #expect(result.toggles == [true, false])
    }

    @Test func leavesKeyboardsAlone() async throws {
        #expect(try await typed(usbHid: true, presses: ["k", "t", "swipe_up"], expected: 0).texts.isEmpty)
    }

    /// The events themselves; none of them reaches macOS.
    private func events(_ action: DPHidAction) async throws -> [CGEvent] {
        nonisolated(unsafe) var list: [CGEvent] = []
        try await MacKeys { list.append($0) }.press(action)
        return list
    }

    @Test func holdsModifiersAroundTheKey() async throws {
        let list = try await events(.with { $0.hotkey = .with { $0.modifiers = 8 | 2; $0.keycodes = [0x04] } })
        #expect(list.map { $0.getIntegerValueField(.keyboardEventKeycode) }
            == [kVK_Shift, kVK_Command, kVK_ANSI_A, kVK_ANSI_A, kVK_Command, kVK_Shift].map(Int64.init))
        #expect(list.map(\.type) == [.flagsChanged, .flagsChanged, .keyDown, .keyUp, .flagsChanged, .flagsChanged])
        #expect(list[2].flags.contains([.maskShift, .maskCommand]))
        #expect(!list[5].flags.contains(.maskShift))
    }

    @Test func typesAnyCharacter() async throws {
        let list = try await events(text("ї👍"))
        let typed = list.filter { $0.type == .keyDown }.map { event in
            var length = 0
            var units = [UniChar](repeating: 0, count: 8)
            event.keyboardGetUnicodeString(maxStringLength: 8, actualStringLength: &length, unicodeString: &units)
            return String(decoding: units.prefix(length), as: UTF16.self)
        }
        #expect(typed == ["ї", "👍"])
    }

    @Test func remembersARefusedKeyUntilOneIsAllowed() {
        let permission = KeyPermission()
        #expect(!permission.refused)
        permission.note(allowed: false)
        #expect(permission.refused)
        permission.note(allowed: true)
        #expect(!permission.refused)
    }

    @Test func refusesKeysAMacDoesNotHave() async {
        await #expect(throws: HostActionError.self) { _ = try await events(.with { $0.hotkey = .with { $0.keycodes = [0x47] } }).count }
    }
}

/// Keeps what the host sends.
private final class RecordingChannel: LinkChannel, @unchecked Sendable {
    let kind = LinkKind.wifi
    let name = "recording"
    let events: AsyncStream<ChannelEvent>
    private let sent = OSAllocatedUnfairLock(initialState: [Data]())
    init() { events = AsyncStream { _ in } }
    func send(_ envelope: Data) { sent.withLock { $0.append(envelope) } }
    func close(_ reason: CloseReason) {}
    var toggles: [Bool] {
        sent.withLock { $0 }.compactMap { data in
            guard case .tileUpdate(let update) = try? DPEnvelope(serializedBytes: data).body, update.hasToggleState else { return nil }
            return update.toggleState
        }
    }
}
