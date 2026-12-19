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

    public init(volume: Float? = nil, muted: Bool = false, media: Media = .none) {
        self.volume = volume
        self.muted = muted
        self.media = media
    }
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
            },
        ]
    }
}

/// Which music is on, from what the players announce. A pause keeps the music keys for a while, so that the same key
/// can go on playing.
public struct MediaTracker: Sendable {
    public static let pausedFor: TimeInterval = 300

    private var players: [String: (state: SideState.Media, since: Date)] = [:]

    public init() {}

    /// - Parameter playerState: "Playing", "Paused" or "Stopped", as Music and Spotify say it; nil = the player quit.
    public mutating func update(player: String, playerState: String?, now: Date = Date()) {
        switch playerState?.lowercased() {
        case "playing": players[player] = (.playing, now)
        case "paused": players[player] = (.paused, now)
        default: players[player] = nil
        }
    }

    public func media(now: Date = Date()) -> SideState.Media {
        if players.values.contains(where: { $0.state == .playing }) { return .playing }
        return players.values.contains { now.timeIntervalSince($0.since) < Self.pausedFor } ? .paused : .none
    }
}
