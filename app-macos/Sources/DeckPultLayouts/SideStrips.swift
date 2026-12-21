import DeckPultProtocol
import Foundation

/// What the strips beside a deck's grid show (D-051, docs/ARCHITECTURE.md "Side strips").
public struct SideState: Equatable, Sendable {
    public enum Media: String, Sendable {
        case none = "", playing, paused
    }

    /// 0...1, or nil if the sound output has no volume control (many displays).
    public var volume: Float?
    public var muted: Bool
    public var media: Media
    /// The deck sends the music keys here instead of pressing them as a keyboard would.
    public var takesMediaKeys: Bool

    public init(volume: Float? = nil, muted: Bool = false, media: Media = .none, takesMediaKeys: Bool = false) {
        self.volume = volume
        self.muted = muted
        self.media = media
        self.takesMediaKeys = takesMediaKeys
    }
}

public enum SideMediaKey: String, Sendable {
    case play, next
}

/// The computer's side of the strips (CoreAudio and friends in `DeckPultApp`, a fake in tests).
@MainActor
public protocol SideControls: AnyObject {
    var state: SideState { get }
    /// Called after every change of `state`, whoever made it.
    var onChange: (@MainActor () -> Void)? { get set }
    /// Turns the volume and ends mute.
    func changeVolume(byPercent delta: Int) throws
    func toggleMute() throws
    func lockScreen() throws
    func press(_ key: SideMediaKey) throws
}

enum SideStrips {
    /// Reserved page id of the strips' messages. No layout page can have it: ids have no "@".
    static let pageId = "@side"

    static func updates(for state: SideState) -> [DPTileUpdate] {
        [
            .with {
                $0.pageID = pageId
                $0.keyID = "volume"
                $0.progress = state.volume.map { max(0, min(1, $0)) } ?? -1
                $0.toggleState = state.muted
            },
            .with {
                $0.pageID = pageId
                $0.keyID = "media"
                $0.valueText = state.media.rawValue
                $0.toggleState = state.takesMediaKeys
            },
        ]
    }
}

/// Which music is on, from what the players announce. A pause keeps the music keys for a while, so that the same key
/// can go on playing.
public struct MediaTracker: Sendable {
    public static let pausedFor: TimeInterval = 300
    /// A browser says nothing about playback; only whether it has a sound output open is known. A shorter sound than
    /// `soundFor` is ignored. A browser closes the output some 10 seconds after the sound ends, so what was open for less
    /// than `playedFor` was a chime, not music, and leaves no pause behind.
    public static let soundFor: TimeInterval = 1.5
    public static let playedFor: TimeInterval = 20

    private var players: [String: (state: SideState.Media, since: Date)] = [:]
    private var sounding: [String: Date] = [:]
    private var browsers: Set<String> = []

    public init() {}

    /// - Parameter playerState: "Playing", "Paused" or "Stopped", as Music and Spotify say it; nil = the player quit.
    public mutating func update(player: String, playerState: String?, now: Date = Date()) {
        switch playerState?.lowercased() {
        case "playing": players[player] = (.playing, now)
        case "paused": players[player] = (.paused, now)
        default: players[player] = nil
        }
    }

    /// - Parameter browsers: the browsers with an open sound output, to be told about once a second.
    /// - Returns: whether anything changed.
    public mutating func update(sounding browsers: Set<String>, now: Date = Date()) -> Bool {
        var changed = false
        self.browsers.formUnion(browsers)
        for (browser, since) in sounding where !browsers.contains(browser) {
            sounding[browser] = nil
            guard players[browser] != nil else { continue }
            players[browser] = now.timeIntervalSince(since) < Self.playedFor ? nil : (.paused, now)
            changed = true
        }
        for browser in browsers {
            let since = sounding[browser] ?? now
            sounding[browser] = since
            if players[browser]?.state != .playing, now.timeIntervalSince(since) >= Self.soundFor {
                players[browser] = (.playing, now)
                changed = true
            }
        }
        return changed
    }

    /// Whether a browser is among what plays or has just paused.
    public func browserPlays(now: Date = Date()) -> Bool {
        players.contains { browsers.contains($0.key) && ($0.value.state == .playing || now.timeIntervalSince($0.value.since) < Self.pausedFor) }
    }

    /// Whether Music, Spotify or the like plays now.
    public var otherPlays: Bool {
        players.contains { !browsers.contains($0.key) && $0.value.state == .playing }
    }

    public func media(now: Date = Date()) -> SideState.Media {
        if players.values.contains(where: { $0.state == .playing }) { return .playing }
        return players.values.contains { now.timeIntervalSince($0.since) < Self.pausedFor } ? .paused : .none
    }
}
