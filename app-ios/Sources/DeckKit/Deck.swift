import CoreGraphics
import DeckPultProtocol
import DeckPultWire
import Foundation
import Observation

/// What a tile shows now, over the layout's own values. Observed one by one, so that a new number redraws one tile.
@MainActor @Observable
public final class LiveTile {
    public fileprivate(set) var label: String?
    public fileprivate(set) var iconId: String?
    public fileprivate(set) var color: UInt32?
    public fileprivate(set) var value = ""
    /// 0...1; nil = none.
    public fileprivate(set) var progress: Double?
    public fileprivate(set) var isOn = false
    /// Dials: the layer a tap chose, 0...2.
    public fileprivate(set) var layer: UInt32 = 0
}

/// The deck's end of the protocol (docs/LINK.md), the same as `tools/virtual-deck/src/deck.ts` is for the browser: it keeps
/// the link to the computer, takes pages and live values, and reports what the fingers do. It is no keyboard: the computer
/// presses the keys (D-091). Pages are borrowed: every link starts without any, and the computer sends them again.
@MainActor @Observable
public final class Deck {
    public enum Status: Equatable, Sendable {
        /// No computer yet: scan a code.
        case unpaired
        case connecting
        case connected
        /// The computer speaks another version of the protocol.
        case outdated
    }

    public struct Layout: Equatable, Sendable {
        public var id: String
        public var revision: UInt32
        public var startPageId: String
        public var rotation: UInt32
        public var pages: [DPPage]
    }

    /// What the strips beside the tiles show; nil until the computer says it.
    public struct Side: Equatable, Sendable {
        /// 0...1; nil = the computer's output has no volume control.
        public var volume: Double?
        public var muted = false
    }

    public private(set) var status: Status
    public private(set) var hostName = ""
    public private(set) var layout: Layout?
    public private(set) var pageId = ""
    public private(set) var side: Side?
    public private(set) var light = false
    /// The computer's choice; nil = the device's own language.
    public private(set) var language: String?
    public private(set) var sleepAfter: TimeInterval = 0
    /// False: the screen is dark until it is touched.
    public private(set) var isAwake = true
    public private(set) var question: DPQuestion?
    /// An answer is on its way: only "back" works.
    public private(set) var questionWaiting = false
    /// The question the user has closed: it does not open by itself again.
    private var closedQuestion = ""
    @ObservationIgnored private var questionSince: ContinuousClock.Instant = .now
    public private(set) var images: [String: CGImage] = [:]

    @ObservationIgnored private var live: [String: LiveTile] = [:]
    @ObservationIgnored private var icons: [String: Data] = [:]
    @ObservationIgnored private var openedFrom: [String] = []
    @ObservationIgnored private var size = (width: 1133, height: 744)

    @ObservationIgnored private let store: PairingStore
    @ObservationIgnored private var pairing: Pairing?
    @ObservationIgnored private var channel: Channel?
    @ObservationIgnored private let finder = HostFinder()
    @ObservationIgnored private var seq: UInt32 = 0
    @ObservationIgnored private var received: UInt32 = 0
    @ObservationIgnored private var acknowledged = false
    @ObservationIgnored private var committed = false
    @ObservationIgnored private var staged: (begin: DPLayoutBegin, pages: [DPPage?])?
    @ObservationIgnored private var pending: [String: (data: Data, total: Int)] = [:]
    @ObservationIgnored private var retry: Task<Void, Never>?
    @ObservationIgnored private var idle: Task<Void, Never>?
    @ObservationIgnored private var running = false
    @ObservationIgnored private var delay = Deck.shortestRetry
    @ObservationIgnored private var connectedAt: ContinuousClock.Instant?

    static let shortestRetry = 1.0
    static let longestRetry = 10.0
    static let idleTimeout = 15.0
    static let helloTimeout = 5.0
    /// A link that ended sooner was no success: perhaps another device uses the same code and took it over.
    static let stable = Duration.seconds(15)
    static let sidePage = "@side"
    private static let weatherPage = "@weather"
    private static let protocolVersion = UInt32(DPProtocolVersion.current.rawValue)
    private static let maxPages = 256

    public init(store: PairingStore) {
        self.store = store
        pairing = store.load()
        status = pairing == nil ? .unpaired : .connecting
    }

    // MARK: - The computer

    public var isPaired: Bool { pairing != nil }

    /// Joins the computer of a scanned code. False: it is not a DeckPult code.
    public func pair(code: String) -> Bool {
        guard let pairing = Pairing(code: code) else { return false }
        disconnect()
        clear()
        self.pairing = pairing
        store.save(pairing)
        status = .connecting
        start()
        return true
    }

    public func forgetComputer() {
        disconnect()
        clear()
        pairing = nil
        store.save(nil)
        status = .unpaired
    }

    /// The screen in points. Told to the computer when connecting.
    public func resize(width: Double, height: Double) {
        size = Arrangement.deckSize(width: width, height: height)
    }

    /// The app is on the screen: connect and stay connected.
    public func start() {
        running = true
        delay = Self.shortestRetry
        guard channel == nil else { return }
        pairing = store.load() ?? pairing  // the name from the code again, not an address found on another day
        connect()
    }

    /// The app leaves the screen; iOS would cut the connection without a word.
    public func stop() {
        running = false
        disconnect()
        if pairing != nil { status = .connecting }
    }

    private func disconnect() {
        retry?.cancel()
        finder.stop()
        let old = channel
        channel = nil  // first: its end is no news
        old?.close()
        linkEnded()
    }

    private func clear() {
        (layout, side, question) = (nil, nil, nil)
        (pageId, hostName) = ("", "")
        openedFrom = []
        live = [:]
        icons = [:]
        images = [:]
    }

    private func connect() {
        retry?.cancel()
        guard running, channel == nil, let pairing else { return }
        (seq, received, acknowledged, committed, staged, pending) = (0, 0, false, false, nil, [:])
        let id = UUID()
        current = id
        channel = Channel(pairing: pairing, host: pairing.host, port: pairing.port) { [weak self] event in
            guard let self, self.current == id else { return }
            switch event {
            case .open: self.hello()
            case .envelope(let data): self.take(data)
            case .closed: self.lost()
            }
        }
        expect(within: Self.helloTimeout)
    }

    /// Tells a late event of an older channel from one of the present one.
    @ObservationIgnored private var current: UUID?

    private func expect(within seconds: Double) {
        idle?.cancel()
        idle = Task { [weak self] in
            try? await Task.sleep(for: .seconds(seconds))
            guard !Task.isCancelled else { return }
            self?.channel?.close()
        }
    }

    private func linkEnded() {
        idle?.cancel()
        current = nil
        connectedAt = nil
        side = nil
        (question, questionWaiting) = (nil, false)
    }

    private func lost() {
        channel = nil
        if let connectedAt, connectedAt.duration(to: .now) > Self.stable { delay = Self.shortestRetry }
        linkEnded()
        guard running, pairing != nil else { return }
        status = .connecting
        let wait = delay
        delay = min(Self.longestRetry, delay * 2)
        retry = Task { [weak self] in
            try? await Task.sleep(for: .seconds(wait))
            guard !Task.isCancelled else { return }
            self?.connect()
        }
        if let hostId = pairing?.hostId {
            finder.find(hostId: hostId) { [weak self] host, port in
                guard let self, self.channel == nil, self.pairing?.hostId == hostId else { return }
                guard self.pairing?.host != host || self.pairing?.port != port else { return }
                // Only for this run: the name from the code outlives an address.
                self.pairing?.host = host
                self.pairing?.port = port
                self.connect()
            }
        }
    }

    // MARK: - Messages

    private func send(_ body: DPEnvelope.OneOf_Body) {
        guard let channel else { return }
        seq += 1
        let envelope = DPEnvelope.with {
            $0.seq = seq
            $0.ack = received
            $0.body = body
        }
        if let data = try? envelope.serializedData() { channel.send(data) }
    }

    /// For everything but the handshake: nothing goes out before the computer has answered.
    private func report(_ body: DPEnvelope.OneOf_Body) {
        if status == .connected { send(body) }
    }

    private func hello() {
        guard let pairing else { return }
        send(.hello(.with {
            $0.protocolVersion = Self.protocolVersion
            $0.firmwareVersion = "ios"
            $0.deviceID = pairing.deviceId
            $0.boardID = "web-deck"  // the computer presses the keys of such a deck
            $0.width = UInt32(size.width)
            $0.height = UInt32(size.height)
            $0.shape = .rect
            $0.capabilities = .with {
                $0.wifi = true
                $0.touchPoints = 5
                $0.psram = true
                $0.questions = true
            }
            $0.transport = .wifi
        }))
    }

    private func fail(_ code: DPErrorCode, _ message: String) {
        send(.error(.with {
            $0.code = code
            $0.message = message
            $0.inReplyTo = received
        }))
    }

    private func take(_ data: Data) {
        guard let envelope = try? DPEnvelope(serializedBytes: data) else {
            return fail(.unexpectedMessage, "cannot decode Envelope")
        }
        received = envelope.seq
        expect(within: Self.idleTimeout)
        switch envelope.body {
        case .helloAck(let ack): return acknowledge(ack)
        case .ping(let ping): return send(.pong(.with { $0.timestampMs = ping.timestampMs }))
        case .pong, .error: return
        default: break
        }
        guard acknowledged, status == .connected else { return fail(.unexpectedMessage, "expected HelloAck") }
        switch envelope.body {
        case .layoutBegin(let begin):
            guard begin.pageCount <= Self.maxPages else { return fail(.badLayout, "too many pages") }
            staged = (begin, Array(repeating: nil, count: Int(begin.pageCount)))
        case .layoutPage(let part):
            guard let begin = staged?.begin, begin.revision == part.revision, part.index < begin.pageCount, part.hasPage else {
                return fail(.badLayout, "LayoutPage does not fit")
            }
            staged?.pages[Int(part.index)] = part.page
        case .layoutCommit(let commit): commitLayout(commit.revision)
        case .tileUpdate(let update): apply(update)
        case .iconChunk(let chunk): take(chunk)
        case .settingsUpdate(let settings):
            if settings.hasLight { light = settings.light }
            if settings.hasLanguage { language = settings.language.isEmpty ? nil : settings.language }
            if settings.hasSleepAfterS { sleepAfter = TimeInterval(settings.sleepAfterS) }
        case .screenPower(let power): isAwake = power.on
        case .question(let question):
            if question != self.question { questionSince = .now }
            if question.show { closedQuestion = "" }
            self.question = question.id.isEmpty ? nil : question
            questionWaiting = false
        case .activePage(let active):
            guard page(active.pageID) != nil else { return fail(.unknownPage, "unknown page") }
            openedFrom = []
            pageId = active.pageID
        case .layoutPageRequest(let request):
            guard let layout, layout.revision == request.revision else { return fail(.badLayout, "another revision is active") }
            guard request.index < layout.pages.count else { return fail(.unknownPage, "no such page") }
            send(.layoutPage(.with {
                $0.revision = request.revision
                $0.index = request.index
                $0.page = layout.pages[Int(request.index)]
            }))
        case .iconRequest(let request):
            guard let icon = icons[request.iconID], request.offset < icon.count else { return fail(.unknownIcon, "no such icon") }
            send(.iconChunk(.with {
                $0.iconID = request.iconID
                $0.offset = request.offset
                $0.totalSize = UInt32(icon.count)
                $0.data = Data(icon.dropFirst(Int(request.offset)).prefix(IconFile.maxChunk))
            }))
        default: fail(.unexpectedMessage, "unexpected message")
        }
    }

    private func acknowledge(_ ack: DPHelloAck) {
        acknowledged = true
        hostName = ack.hostName
        connectedAt = .now
        finder.stop()
        guard ack.protocolVersion == Self.protocolVersion else {
            status = .outdated
            return
        }
        status = .connected
        if !ack.hostID.isEmpty, var saved = store.load(), saved.hostId != ack.hostID {
            saved.hostId = ack.hostID
            store.save(saved)
        }
        pairing?.hostId = ack.hostID.isEmpty ? nil : ack.hostID
        send(.wifiStatus(.with { $0.state = .connected }))
        sendLayoutState()
    }

    private func sendLayoutState() {
        guard committed, let layout else { return send(.layoutState(DPLayoutState())) }
        send(.layoutState(.with {
            $0.layoutID = layout.id
            $0.revision = layout.revision
            $0.pageCount = UInt32(layout.pages.count)
            $0.startPageID = layout.startPageId
            $0.rotation = layout.rotation
            $0.wallpaper = wallpaper
            $0.transition = transition
            $0.missingIcons = Array(usedIcons().filter { icons[$0] == nil }.prefix(64))
        }))
    }

    /// Kept only to be reported back: the app has its own ground and movements.
    @ObservationIgnored private var wallpaper = ""
    @ObservationIgnored private var transition = DPPageTransition.unspecified

    private func usedIcons() -> [String] {
        var seen: Set<String> = []
        return (layout?.pages ?? []).flatMap(\.tiles).flatMap { [$0.iconID, $0.toggleOn.iconID] }
            .filter { IconFile.isUploaded($0) && seen.insert($0).inserted }
    }

    private func commitLayout(_ revision: UInt32) {
        guard let (begin, parts) = staged, begin.revision == revision else { return fail(.badLayout, "LayoutCommit does not fit") }
        staged = nil
        let pages = parts.compactMap { $0 }
        guard !pages.isEmpty, pages.count == parts.count, Set(pages.map(\.pageID)).count == pages.count,
              begin.startPageID.isEmpty || pages.contains(where: { $0.pageID == begin.startPageID }),
              [0, 90, 180, 270].contains(begin.rotation)
        else { return fail(.badLayout, "incomplete or invalid layout") }
        // A page that stays keeps its values until the computer sends new ones: no flicker after a short break.
        var kept: [String: LiveTile] = [:]
        for page in pages {
            let same = self.page(page.pageID) == page
            for tile in page.tiles {
                let key = Self.key(page.pageID, tile.keyID)
                kept[key] = same ? live[key] ?? LiveTile() : LiveTile()
            }
        }
        live = kept
        wallpaper = begin.wallpaper
        transition = begin.transition
        layout = Layout(id: begin.layoutID, revision: revision, startPageId: begin.startPageID.isEmpty ? pages[0].pageID : begin.startPageID,
                        rotation: begin.rotation, pages: pages)
        committed = true
        openedFrom.removeAll { page($0) == nil }
        if page(pageId) == nil {
            openedFrom = []
            pageId = layout!.startPageId
        }
        let used = Set(usedIcons())
        icons = icons.filter { used.contains($0.key) }
        images = images.filter { used.contains($0.key) }
        sendLayoutState()
    }

    private func apply(_ update: DPTileUpdate) {
        if update.pageID == Self.sidePage {
            guard update.keyID == "volume" else { return }  // "media": this deck has no music keys of its own
            var side = self.side ?? Side()
            if update.hasProgress { side.volume = update.progress < 0 ? nil : Double(min(1, update.progress)) }
            if update.hasToggleState { side.muted = update.toggleState }
            self.side = side
            return
        }
        if update.pageID == Self.weatherPage { return }
        guard page(update.pageID) != nil else { return fail(.unknownPage, "unknown page") }
        guard let tile = live[Self.key(update.pageID, update.keyID)] else { return fail(.unknownTile, "unknown tile") }
        if update.hasLabel { tile.label = update.label }
        if update.hasIconID { tile.iconId = update.iconID }
        if update.hasBgColor { tile.color = update.bgColor }
        if update.hasValueText { tile.value = update.valueText }
        if update.hasProgress { tile.progress = update.progress < 0 ? nil : Double(min(1, update.progress)) }
        if update.hasToggleState { tile.isOn = update.toggleState }
    }

    private func take(_ chunk: DPIconChunk) {
        let id = chunk.iconID
        let total = Int(chunk.totalSize)
        if chunk.offset == 0 { pending[id] = (Data(), total) }
        guard IconFile.isUploaded(id), !chunk.data.isEmpty, chunk.data.count <= IconFile.maxChunk, total <= IconFile.maxSize,
              var icon = pending[id], icon.total == total, icon.data.count == Int(chunk.offset), icon.data.count + chunk.data.count <= total
        else {
            pending[id] = nil
            return fail(.badIconChunk, "bad chunk")
        }
        icon.data.append(chunk.data)
        pending[id] = icon
        guard icon.data.count == total else { return }
        pending[id] = nil
        guard IconFile.fits(id, icon.data), let image = IconFile.image(icon.data) else { return fail(.badIconChunk, "bad icon") }
        icons[id] = icon.data
        images[id] = image
        sendLayoutState()
    }

    // MARK: - Pages

    private static func key(_ page: String, _ tile: String) -> String { "\(page)/\(tile)" }

    public func page(_ id: String) -> DPPage? { layout?.pages.first { $0.pageID == id } }
    public func live(_ page: String, _ tile: String) -> LiveTile? { live[Self.key(page, tile)] }

    public enum Swipe: Sendable {
        case left, right, up, down

        var wire: DPSwipeDirection {
            switch self {
            case .left: .left
            case .right: .right
            case .up: .up
            case .down: .down
            }
        }

        /// The same names as in the firmware.
        var key: String { "swipe_\(self)" }
    }

    public enum SwipeEffect: Equatable, Sendable {
        case page(String)
        /// The computer presses keys.
        case keys
    }

    /// What a swipe on the current page would do.
    public func effect(of swipe: Swipe) -> SwipeEffect? { resolve(swipe).effect }

    private func resolve(_ swipe: Swipe) -> (action: DPSwipeAction, effect: SwipeEffect?) {
        guard let pages = layout?.pages, let at = pages.firstIndex(where: { $0.pageID == pageId }) else { return (.none, nil) }
        let own = pages[at].swipes.first { $0.direction == swipe.wire }
        var action = own?.action ?? .unspecified
        if action == .unspecified { action = swipe == .left ? .nextPage : swipe == .right ? .prevPage : .none }
        let target: String?
        switch action {
        case .nextPage: target = pages[(at + 1) % pages.count].pageID
        case .prevPage: target = pages[(at + pages.count - 1) % pages.count].pageID
        case .back: target = openedFrom.last ?? layout?.startPageId
        case .openPage: target = own?.targetPageID
        case .hid: return (action, own?.hidActions.isEmpty == false ? .keys : nil)
        default: target = nil
        }
        guard let target, target != pageId, page(target) != nil else { return (action, nil) }
        return (action, .page(target))
    }

    public func swipe(_ swipe: Swipe) {
        let (action, effect) = resolve(swipe)
        switch effect {
        case .keys: press(page: pageId, key: swipe.key, long: false)
        case .page(let target):
            switch action {
            case .openPage: openedFrom.append(pageId)
            case .back: _ = openedFrom.popLast()
            default: openedFrom = []
            }
            pageId = target
        case nil: break
        }
    }

    /// Whether the last step went back out of `page`: it is no longer on the way here.
    public func isBack(from page: String) -> Bool { !openedFrom.contains(page) }

    /// From the overview, or home: clears the way back.
    public func show(_ page: String) {
        guard self.page(page) != nil else { return }
        openedFrom = []
        pageId = page
    }

    public func goHome() { if let start = layout?.startPageId { show(start) } }

    // MARK: - Fingers

    /// A tap on a tile of the current page, or a long press.
    public func press(_ keyId: String, long: Bool = false) {
        guard let tile = page(pageId)?.tiles.first(where: { $0.keyID == keyId }) else { return }
        switch tile.kind {
        case .folder where tile.targetPageID.isEmpty:
            pageId = openedFrom.popLast() ?? layout?.startPageId ?? pageId
        case .folder:
            guard page(tile.targetPageID) != nil, tile.targetPageID != pageId else { return }
            // A folder that leads back to where one came from is a way back, not one deeper.
            if openedFrom.last == tile.targetPageID { openedFrom.removeLast() } else { openedFrom.append(pageId) }
            pageId = tile.targetPageID
        case .encoder:
            guard let live = live(pageId, keyId) else { return }
            live.layer = (live.layer + 1) % 3
            turn(keyId, by: 0, pressed: true)
        default: press(page: pageId, key: keyId, long: long)
        }
    }

    private func press(page: String, key: String, long: Bool) {
        for press in long ? [DPPressType.down, .long, .up] : [.down, .up] {
            report(.keyEvent(.with {
                $0.pageID = page
                $0.keyID = key
                $0.press = press
            }))
        }
    }

    public func turn(_ keyId: String, by delta: Int, pressed: Bool = false) {
        let layer = live(pageId, keyId)?.layer ?? 0
        report(.encoderEvent(.with {
            $0.pageID = pageId
            $0.encoderID = keyId
            $0.delta = Int32(delta)
            $0.layer = layer
            $0.pressed = pressed
        }))
    }

    /// Turns the computer's volume by percent points.
    public func changeVolume(by delta: Int) {
        guard delta != 0 else { return }
        report(.encoderEvent(.with {
            $0.pageID = Self.sidePage
            $0.encoderID = "volume"
            $0.delta = Int32(delta)
        }))
    }

    public func toggleMute() {
        report(.encoderEvent(.with {
            $0.pageID = Self.sidePage
            $0.encoderID = "volume"
            $0.pressed = true
        }))
    }

    /// Changes the colours here at once; the computer keeps the choice.
    public func setLight(_ light: Bool) {
        self.light = light
        press(page: Self.sidePage, key: light ? "light" : "dark", long: false)
    }

    public func sleep() { isAwake = false }
    public func wake() { isAwake = true }

    /// The question to show over the page now, if any (docs/CLAUDE-QUESTIONS.md).
    public var openQuestion: DPQuestion? {
        guard let question, question.id != closedQuestion, question.show || question.pageIds.contains(pageId) else { return nil }
        return question
    }

    /// Answers count only a second after the question has changed: a finger may already be on its way.
    static let answerGuard = Duration.seconds(1)

    public func answer(_ action: DPQuestionAction) {
        guard let question else { return }
        if action == .close {
            closedQuestion = question.id
        } else {
            guard !questionWaiting, status == .connected, questionSince.duration(to: .now) >= Self.answerGuard else { return }
            questionWaiting = true
        }
        report(.questionAnswer(.with {
            $0.id = question.id
            $0.action = action
        }))
    }
}
