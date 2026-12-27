import DeckKit
import DeckPultProtocol
import SwiftUI

/// What the fingers do on the deck: presses, swipes from page to page, dials and the volume. The rules are those of the web
/// deck (deck-web/src/App.svelte). Several fingers work at once; a page on its way can be caught.
@MainActor @Observable
final class Hands {
    enum Key: Hashable {
        case tile(String)
        case home, colors, sleep, volume, title
    }

    let deck: Deck
    var metrics: Metrics { didSet { if metrics != oldValue { settleAtOnce() } } }
    /// Keys under a finger.
    private(set) var pressed: Set<Key> = []
    /// How far the page is moved.
    private(set) var offset = 0.0
    private(set) var horizontal = true
    /// The page left by the last swipe and the side it is on (-1 before, 1 after), until the movement ends.
    private var leaving: (page: String, side: Int)?
    /// A page that opens out of a tile, or goes back into it. `open` runs from 0 to 1.
    var zoom: Zoom?
    var open = 1.0
    /// A level a finger sets, shown before the computer has answered.
    private(set) var dial: (key: String, level: Int)?
    private(set) var volume: Double?

    struct Zoom: Equatable {
        var top: String
        var below: String
        /// The tile; nil: the page fades in.
        var tile: CGRect?
    }

    @ObservationIgnored var onTitle: () -> Void = {}
    @ObservationIgnored var onPress: () -> Void = {}
    @ObservationIgnored var calm = false

    @ObservationIgnored private var fingers: [AnyHashable: Finger] = [:]
    @ObservationIgnored private var dialEnd: Task<Void, Never>?
    @ObservationIgnored private var volumeEnd: Task<Void, Never>?
    @ObservationIgnored private var shown = ""
    @ObservationIgnored private var swiped = ""
    @ObservationIgnored private lazy var glide = Glide(response: 0.4, rest: 0.4) { [unowned self] in offset } set: { [unowned self] in offset = $0 }
    @ObservationIgnored private lazy var zoomGlide = Glide(response: 0.38, rest: 0.002) { [unowned self] in open } set: { [unowned self] in open = $0 }

    static let slop = 10.0
    static let longPress = Duration.milliseconds(400)
    /// Points a finger has to go, or would go on to, for a swipe that presses keys.
    static let keySwipe = 120.0

    private enum Doing {
        case press
        case swipe
        case turn(Dial, horizontal: Bool)
        case volume(from: Double)
        case done
    }

    private struct Finger {
        var start: CGPoint
        var key: Key?
        var doing = Doing.press
        var from = 0.0
        var speed = VelocityTracker()
        var timer: Task<Void, Never>?
    }

    init(deck: Deck, metrics: Metrics) {
        self.deck = deck
        self.metrics = metrics
        shown = deck.pageId
    }

    // MARK: - What is where

    func arrangement(_ page: DPPage) -> Arrangement {
        Arrangement(page: page, rotation: deck.layout?.rotation ?? 0, phone: metrics.phone, upright: metrics.upright)
    }

    func frame(_ cell: Arrangement.Cell, in arrangement: Arrangement) -> CGRect {
        metrics.frame(col: cell.col, row: cell.row, cols: cell.cols, rows: cell.rows, of: (arrangement.cols, arrangement.rows))
    }

    private func key(at point: CGPoint) -> Key? {
        let near = { (rect: CGRect) in rect.insetBy(dx: -6, dy: -6).contains(point) }
        if near(metrics.home) { return .home }
        if near(metrics.colors) { return .colors }
        if let sleep = metrics.sleep, near(sleep) { return .sleep }
        if near(metrics.volume), deck.side?.volume != nil { return .volume }
        if metrics.header.contains(point), point.x < metrics.header.midX - 60 { return .title }
        guard let page = deck.page(deck.pageId) else { return nil }
        let arrangement = arrangement(page)
        return arrangement.cells.first { frame($0, in: arrangement).contains(point) }.map { .tile(page.tiles[$0.tile].keyID) }
    }

    private func tile(_ key: Key?) -> DPTile? {
        guard case .tile(let id) = key else { return nil }
        return deck.page(deck.pageId)?.tiles.first { $0.keyID == id }
    }

    // MARK: - Fingers

    func began(_ id: AnyHashable, at point: CGPoint, time: Double) {
        var finger = Finger(start: point)
        if glide.isRunning, abs(offset) > Self.slop {
            glide.stop()
            startSwipe(&finger, at: point, time: time)
            fingers[id] = finger
            return
        }
        finger.key = key(at: point)
        if let key = finger.key {
            pressed.insert(key)
            if key != .title { onPress() }
            if case .tile(let tileId) = key, tile(key)?.kind != .encoder {
                finger.timer = Task { [weak self] in
                    try? await Task.sleep(for: Self.longPress)
                    guard !Task.isCancelled, let self, self.fingers[id] != nil else { return }
                    self.fingers[id]?.doing = .done
                    self.pressed.remove(key)
                    self.press(tileId, long: true)
                }
            }
        }
        fingers[id] = finger
    }

    func moved(_ id: AnyHashable, to point: CGPoint, time: Double) {
        guard var finger = fingers[id] else { return }
        defer { fingers[id] = finger }
        let dx = point.x - finger.start.x
        let dy = point.y - finger.start.y
        switch finger.doing {
        case .done: return
        case .volume(let from):
            let length = metrics.upright ? metrics.volume.width : metrics.volume.height
            setVolume(from + (metrics.upright ? dx : -dy) / length)
        case .turn(var dial, let horizontal):
            guard case .tile(let key) = finger.key else { return }
            let steps = dial.move(horizontal ? dx : -dy)
            finger.doing = .turn(dial, horizontal: horizontal)
            if steps != 0 { deck.turn(key, by: steps) }
            if let level = dial.level { self.dial = (key, level) }
        case .swipe:
            let length = self.length
            offset = max(-length, min(length, finger.from + (horizontal ? dx : dy)))
            finger.speed.add(offset, at: time)
        case .press:
            guard hypot(dx, dy) >= Self.slop else { return }
            release(finger)
            if finger.key == .volume {
                volumeEnd?.cancel()
                finger.start = point
                finger.doing = .volume(from: volume ?? deck.side?.volume ?? 0)
                return
            }
            if let tile = tile(finger.key), tile.kind == .encoder {
                dialEnd?.cancel()
                let live = deck.live(deck.pageId, tile.keyID)
                let from = self.dial?.key == tile.keyID ? self.dial?.level : live?.progress.map { Int(($0 * 100).rounded()) }
                let across = abs(dx) >= abs(dy)
                finger.doing = .turn(Dial(from: from, length: across ? size(of: tile).width : size(of: tile).height), horizontal: across)
                finger.start = point
                return
            }
            let swiping = fingers.values.contains { if case .swipe = $0.doing { true } else { false } }
            guard !swiping, zoom == nil, deck.layout != nil else {
                finger.doing = .done
                return
            }
            glide.stop()
            (offset, leaving) = (0, nil)
            horizontal = abs(dx) >= abs(dy)
            startSwipe(&finger, at: point, time: time)
        }
    }

    func ended(_ id: AnyHashable, at point: CGPoint, time: Double, cancelled: Bool) {
        guard let finger = fingers.removeValue(forKey: id) else { return }
        release(finger)
        switch finger.doing {
        case .done: return
        case .volume:
            volumeEnd = after(.milliseconds(700)) { $0.volume = nil }
        case .turn:
            dialEnd = after(.milliseconds(600)) { $0.dial = nil }  // until the computer's answers are here
        case .swipe:
            let speed = finger.speed.velocity(at: time)
            cancelled || offset == 0 ? settle(0) : endSwipe(speed)
        case .press:
            guard !cancelled, let key = finger.key else { return }
            activate(key)
        }
    }

    func activate(_ key: Key) {
        switch key {
        case .tile(let id): press(id)
        case .home: deck.goHome()
        case .colors: deck.setLight(!deck.light)
        case .sleep: deck.sleep()
        case .volume: deck.toggleMute()
        case .title: onTitle()
        }
    }

    private func press(_ keyId: String, long: Bool = false) {
        deck.press(keyId, long: long)
        pageChanged()
    }

    private func release(_ finger: Finger) {
        finger.timer?.cancel()
        if let key = finger.key { pressed.remove(key) }
    }

    private func after(_ time: Duration, _ action: @escaping (Hands) -> Void) -> Task<Void, Never> {
        Task { [weak self] in
            try? await Task.sleep(for: time)
            guard !Task.isCancelled, let self else { return }
            action(self)
        }
    }

    private func size(of tile: DPTile) -> CGSize {
        guard let page = deck.page(deck.pageId) else { return .zero }
        let arrangement = arrangement(page)
        return arrangement.cells.first { page.tiles[$0.tile].keyID == tile.keyID }.map { frame($0, in: arrangement).size } ?? .zero
    }

    private func setVolume(_ value: Double) {
        let old = volume ?? deck.side?.volume ?? 0
        let new = min(1, max(0, value))
        // Whole percent points go out; the rest waits in the finger's way.
        let steps = Int((new * 100).rounded()) - Int((old * 100).rounded())
        volume = new
        deck.changeVolume(by: steps)
    }

    // MARK: - Swipes

    private var length: Double { horizontal ? metrics.size.width : metrics.size.height }

    private func direction(_ offset: Double) -> Deck.Swipe {
        horizontal ? (offset < 0 ? .left : .right) : (offset < 0 ? .up : .down)
    }

    /// The page beside the current one, on the side that comes into view.
    var neighbour: (page: String, side: Int)? {
        guard offset != 0 else { return nil }
        let side = offset > 0 ? -1 : 1
        if let leaving, leaving.side == side { return leaving }
        if case .page(let id) = deck.effect(of: direction(offset)) { return (id, side) }
        return nil
    }

    /// Where a page is drawn. Without a neighbour the page gives way less and less.
    func place(of page: String) -> CGSize {
        guard offset != 0, zoom == nil else { return .zero }
        let next = neighbour
        var at = next == nil ? Motion.rubberband(offset, size: length) : offset
        if let next, page == next.page, page != deck.pageId { at += Double(next.side) * length }
        return horizontal ? CGSize(width: at, height: 0) : CGSize(width: 0, height: at)
    }

    private func startSwipe(_ finger: inout Finger, at point: CGPoint, time: Double) {
        finger.doing = .swipe
        finger.start = point
        finger.from = offset
        finger.speed.add(offset, at: time)
    }

    private func endSwipe(_ speed: Double) {
        let direction = direction(offset)
        let goal = offset + Motion.project(speed)
        let sameWay = goal.sign == offset.sign
        switch deck.effect(of: direction) {
        case .keys? where sameWay && abs(goal) > Self.keySwipe: deck.swipe(direction)
        case .page(let target)? where sameWay && abs(goal) > length / 2:
            let side = offset > 0 ? 1 : -1
            if let leaving, leaving.side == -side, leaving.page != target { break }
            let from = deck.pageId
            swiped = target
            deck.swipe(direction)
            pageChanged()
            leaving = (from, side)
            offset -= Double(side) * length
        default: break
        }
        settle(speed)
    }

    private func settle(_ speed: Double) {
        if calm { return settleAtOnce() }
        glide.go(to: 0, velocity: speed) { [weak self] in self?.leaving = nil }
    }

    private func settleAtOnce() {
        glide.stop()
        zoomGlide.stop()
        (offset, leaving, zoom, open) = (0, nil, nil, 1)
    }

    // MARK: - Other changes of the page

    /// The place of the tile of `page` that opens `target`.
    private func tile(to target: String, on page: String) -> CGRect? {
        guard let page = deck.page(page) else { return nil }
        let arrangement = arrangement(page)
        return arrangement.cells.first { page.tiles[$0.tile].kind == .folder && page.tiles[$0.tile].targetPageID == target }
            .map { frame($0, in: arrangement) }
    }

    /// Call after everything that may have changed the page: it then opens out of its tile, or goes back into it.
    func pageChanged() {
        let now = deck.pageId
        let before = shown
        guard now != before else { return }
        shown = now
        dial = nil
        if swiped == now {
            swiped = ""
            zoomGlide.stop()
            (zoom, open) = (nil, 1)
            return
        }
        swiped = ""
        glide.stop()
        (offset, leaving) = (0, nil)
        guard deck.page(before) != nil, deck.page(now) != nil else { return settleAtOnce() }
        let end: () -> Void = { [weak self] in
            self?.zoom = nil
            self?.open = 1
        }
        if let zoom, zoom.below == now, zoom.top == before { return zoomGlide.go(to: 0, velocity: zoomGlide.velocity, done: end) }
        if let zoom, zoom.top == now, zoom.below == before { return zoomGlide.go(to: 1, velocity: zoomGlide.velocity, done: end) }
        // The way in is looked for first: two pages may lead to each other.
        let into = tile(to: now, on: before)
        let back = into == nil || deck.isBack(from: before) ? tile(to: before, on: now) : nil
        zoom = back.map { Zoom(top: before, below: now, tile: $0) } ?? Zoom(top: now, below: before, tile: into)
        open = back == nil ? 0 : 1
        zoomGlide.go(to: back == nil ? 1 : 0, velocity: 0, done: end)
    }
}

/// A dial under a finger: the rules of dial_event() in firmware/src/ui/deck_ui.c.
struct Dial {
    private let from: Int?
    private let length: Double
    private var steps = 0
    /// What to show meanwhile; nil for a dial without a level.
    private(set) var level: Int?

    init(from: Int?, length: Double) {
        (self.from, self.length, level) = (from, length, from)
    }

    /// `distance` to the right or up. Returns the new steps, each 5 percent points of a level.
    mutating func move(_ distance: Double) -> Int {
        var now = Int(distance / (from == nil ? 22 : max(7, length / 20)))
        if let from {
            let up = { (percent: Int) in (percent + 4) / 5 }
            now = min(up(100 - from), max(-up(from), now))
            level = min(100, max(0, from + now * 5))
        }
        defer { steps = now }
        return now - steps
    }
}
