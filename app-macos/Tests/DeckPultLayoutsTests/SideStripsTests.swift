import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import Foundation
import Testing

@MainActor
private final class FakeSide: SideControls {
    var state = SideState(volume: 0.5) { didSet { onChange?() } }
    var onChange: (@MainActor () -> Void)?
    var locks = 0
    var broken = false

    func changeVolume(byPercent delta: Int) throws {
        if broken { throw HostActionError.executionFailed("broken") }
        state = SideState(volume: (state.volume ?? 0) + Float(delta) / 100, media: state.media)
    }

    func toggleMute() throws { state.muted.toggle() }
    func lockScreen() throws { locks += 1 }
    var pressed: [SideMediaKey] = []
    func press(_ key: SideMediaKey) throws { pressed.append(key) }
}

@Suite("Side strips")
struct SideStripsTests {
    @Test @MainActor func volumeMuteLockAndMusicReachTheDeckAndBack() async throws {
        let root = scratchFolder()
        defer { try? FileManager.default.removeItem(at: root) }
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let engine = ActionEngine(store: HostActionStore(root: root), registry: registry, executor: NoopHostActionExecutor())
        let side = FakeSide()
        engine.side = side
        engine.start()
        defer { engine.stop() }
        let deck = FakeDeck(layout: .init(layoutId: "l", revision: 1, startPageId: "home", pages: [page("home")]))
        let channel = deck.connect(registry, kind: .usb)

        func last(_ key: String) -> DPTileUpdate? {
            deck.received.compactMap { if case .tileUpdate(let u) = $0.body, u.pageID == "@side", u.keyID == key { u } else { nil } }.last
        }
        func turn(_ seq: UInt32, _ delta: Int32, pressed: Bool = false) -> DPEnvelope {
            .with {
                $0.seq = seq
                $0.encoderEvent = .with {
                    $0.pageID = "@side"
                    $0.encoderID = "volume"
                    $0.delta = delta
                    $0.pressed = pressed
                }
            }
        }

        // A deck that has just linked is told the state.
        #expect(await eventually { last("volume")?.progress == 0.5 && last("media")?.valueText == "" })

        channel.deliver(turn(10, 25))
        #expect(await eventually { last("volume")?.progress == 0.75 })
        channel.deliver(turn(11, 0, pressed: true))
        #expect(await eventually { last("volume")?.toggleState == true })

        // The deck shows its own level at once, so a refused turn is corrected.
        side.broken = true
        let before = deck.received.count
        channel.deliver(turn(12, -10))
        #expect(await eventually { deck.received.count >= before + 2 && last("volume")?.progress == 0.75 })

        for (seq, key, press) in [(UInt32(13), "lock", DPPressType.down), (14, "lock", .up), (15, "play", .down),
                                  (16, "play", .up), (17, "next", .down), (18, "next", .up)] {
            channel.deliver(.with {
                $0.seq = seq
                $0.keyEvent = .with {
                    $0.pageID = "@side"
                    $0.keyID = key
                    $0.press = press
                }
            })
        }
        side.state.media = .playing
        #expect(await eventually { side.locks == 1 && side.pressed == [.play, .next] })
        #expect(await eventually { last("media")?.valueText == "playing" && last("media")?.toggleState == false })
        side.state.takesMediaKeys = true
        #expect(await eventually { last("media")?.toggleState == true })
        side.state.volume = nil
        #expect(await eventually { last("volume")?.progress == -1 })
        #expect(side.locks == 1)
    }

    @Test func aBrowserCountsAsAPlayerButItsChimesDoNot() {
        var tracker = MediaTracker()
        let t = Date(timeIntervalSince1970: 1000)
        func tick(_ seconds: TimeInterval, _ browsers: Set<String>) -> SideState.Media {
            _ = tracker.update(sounding: browsers, now: t + seconds)
            return tracker.media(now: t + seconds)
        }
        // A chime: the output stays open for a while after it.
        #expect(tick(0, ["safari"]) == .none)
        #expect(tick(2, ["safari"]) == .playing)
        #expect(tick(10, []) == .none)
        // A video, paused, gone on with, and left paused.
        #expect(tick(100, ["safari"]) == .none)
        #expect(tick(102, ["safari"]) == .playing)
        #expect(tick(160, []) == .paused)
        #expect(tracker.browserPlays(now: t + 160) && !tracker.otherPlays)
        #expect(tick(170, ["safari"]) == .paused)
        #expect(tick(172, ["safari"]) == .playing)
        #expect(tick(200, ["safari", "chrome"]) == .playing)
        #expect(tick(230, []) == .paused)
        #expect(tick(230 + MediaTracker.pausedFor, []) == .none)
        tracker.update(player: "spotify", playerState: "Playing", now: t + 900)
        #expect(!tracker.browserPlays(now: t + 900) && tracker.otherPlays)
    }

    @Test func aPauseKeepsTheMusicKeysForAWhile() {
        var tracker = MediaTracker()
        let t = Date(timeIntervalSince1970: 1000)
        #expect(tracker.media(now: t) == .none)
        tracker.update(player: "a", playerState: "Playing", now: t)
        tracker.update(player: "b", playerState: "Paused", now: t)
        #expect(tracker.media(now: t + 9999) == .playing)
        tracker.update(player: "a", playerState: "Paused", now: t + 10)
        #expect(tracker.media(now: t + 11) == .paused)
        #expect(tracker.media(now: t + 10 + MediaTracker.pausedFor) == .none)
        tracker.update(player: "a", playerState: "Playing", now: t + 400)
        tracker.update(player: "a", playerState: nil, now: t + 401)
        #expect(tracker.media(now: t + 401) == .none)
    }
}
