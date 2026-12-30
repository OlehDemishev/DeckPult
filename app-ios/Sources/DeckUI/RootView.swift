import DeckKit
import DeckPultProtocol
import SwiftUI
#if os(iOS)
import UIKit
#endif

/// The app: the deck, or the way to a computer while there is none.
public struct RootView: View {
    private let deck: Deck
    @AppStorage("keepAwake") private var keepAwake = true
    @AppStorage("vibration") private var vibration = true
    @AppStorage("systemColors") private var systemColors = false
    @State private var showsPages = false
    @State private var showsPairing = false
    /// The computer has been away for more than a moment.
    @State private var isAway = false
    @Environment(\.scenePhase) private var phase
    @Environment(\.colorScheme) private var scheme

    public init(deck: Deck) { self.deck = deck }

    public var body: some View {
        let strings = Texts(language: deck.language)
        GeometryReader { space in
            let safe = space.safeAreaInsets
            let size = CGSize(width: space.size.width + safe.leading + safe.trailing, height: space.size.height + safe.top + safe.bottom)
            Group {
                if deck.isPaired {
                    DeckScreen(deck: deck, metrics: Metrics(size: size, safe: safe), strings: strings, vibration: vibration, isAway: isAway) { showsPages = true }
                } else {
                    PairingView(deck: deck, strings: strings)
                }
            }
            .frame(width: size.width, height: size.height)
            .ignoresSafeArea()
            .onChange(of: size, initial: true) { deck.resize(width: size.width, height: size.height) }
        }
        .sheet(isPresented: $showsPages) {
            PagesSheet(deck: deck, strings: strings) {
                showsPages = false
                showsPairing = true
            }
        }
        .sheet(isPresented: $showsPairing) { PairingView(deck: deck, strings: strings, close: { showsPairing = false }) }
        .preferredColorScheme(systemColors || !deck.isPaired ? nil : deck.light ? .light : .dark)
        .onChange(of: phase, initial: true) {
            switch phase {
            case .active: deck.start()
            case .background: deck.stop()
            default: break
            }
        }
        .onChange(of: scheme, initial: true) { followSystem() }
        .onChange(of: systemColors) { followSystem() }
        .onChange(of: deck.status) { if deck.status == .connected { followSystem() } }
        .task(id: deck.status) {
            isAway = false
            guard deck.status == .connecting else { return }
            try? await Task.sleep(for: .seconds(1.5))
            isAway = !Task.isCancelled
        }
        #if os(iOS)
        .onChange(of: keepAwake, initial: true) { UIApplication.shared.isIdleTimerDisabled = keepAwake }
        .statusBarHidden(deck.isPaired)
        .persistentSystemOverlays(deck.isPaired ? .hidden : .automatic)
        // A swipe across the lower edge is a swipe on the deck first.
        .defersSystemGestures(on: deck.isPaired ? .all : [])
        #endif
    }

    private func followSystem() {
        if systemColors, deck.light != (scheme == .light) { deck.setLight(scheme == .light) }
    }
}

struct DeckScreen: View {
    let deck: Deck
    let metrics: Metrics
    let strings: Texts
    let vibration: Bool
    let isAway: Bool
    let showPages: () -> Void
    @State private var hands: Hands
    @State private var touches = 0
    @State private var lastTouch = Date.now
    @Environment(\.accessibilityReduceMotion) private var calm

    init(deck: Deck, metrics: Metrics, strings: Texts, vibration: Bool, isAway: Bool, showPages: @escaping () -> Void) {
        (self.deck, self.metrics, self.strings, self.vibration, self.isAway, self.showPages) = (deck, metrics, strings, vibration, isAway, showPages)
        _hands = State(initialValue: Hands(deck: deck, metrics: metrics))
    }

    var body: some View {
        let palette = Palette(light: deck.light)
        ZStack {
            if deck.layout != nil {
                DeckView(deck: deck, hands: hands, strings: strings, showPages: showPages)
            } else {
                palette.ground.color
                empty(palette)
            }
            TouchSurface(hands: hands).accessibilityHidden(true)
            if deck.layout == nil {
                // Over the touch surface: without pages this is the only way to the settings.
                Button(strings["ios.settings.title"], action: showPages).buttonStyle(.bordered).buttonBorderShape(.capsule)
                    .frame(maxHeight: .infinity, alignment: .bottom).padding(.bottom, 40)
            }
            if let question = deck.openQuestion {
                QuestionView(deck: deck, question: question, metrics: metrics, palette: palette)
                    .transition(calm ? .opacity : .opacity.combined(with: .scale(scale: 0.94)))
            }
            if isAway || deck.status == .outdated, deck.layout != nil {
                Text(strings[deck.status == .outdated ? "ios.outdated" : "webdeck.connecting"])
                    .font(.subheadline.weight(.semibold)).foregroundStyle(palette.text.color)
                    .padding(.horizontal, 18).padding(.vertical, 10).background(.regularMaterial, in: Capsule())
                    .frame(maxHeight: .infinity, alignment: .top).padding(.top, metrics.header.minY + 6)
                    .allowsHitTesting(false).transition(.opacity)
            }
            if !deck.isAwake {
                Color.black.contentShape(Rectangle())
                    .onTapGesture { deck.wake() }
                    .accessibilityElement().accessibilityLabel(strings["ios.asleep"]).accessibilityAddTraits(.isButton)
                    .transition(.opacity)
            }
        }
        .animation(.easeOut(duration: 0.25), value: deck.isAwake)
        .animation(.easeOut(duration: 0.25), value: isAway)
        .animation(.spring(response: 0.35, dampingFraction: 1), value: deck.openQuestion?.id)
        .sensoryFeedback(trigger: touches) { _, _ in vibration ? .impact(weight: .light) : nil }
        .onChange(of: metrics, initial: true) { hands.metrics = metrics }
        .onChange(of: calm, initial: true) { hands.calm = calm }
        .onChange(of: deck.pageId) { hands.pageChanged() }
        .onAppear {
            hands.onTitle = showPages
            hands.onPress = {
                touches += 1
                lastTouch = .now
            }
        }
        .onChange(of: deck.isAwake) { if deck.isAwake { lastTouch = .now } }
        .task(id: SleepTimer(after: deck.sleepAfter, since: lastTouch, awake: deck.isAwake)) {
            guard deck.sleepAfter > 0, deck.isAwake else { return }
            try? await Task.sleep(for: .seconds(deck.sleepAfter))
            if !Task.isCancelled { deck.sleep() }
        }
    }

    private struct SleepTimer: Equatable {
        var after: TimeInterval
        var since: Date
        var awake: Bool
    }

    private func empty(_ palette: Palette) -> some View {
        VStack(spacing: 12) {
            if deck.status == .connected {
                Text(strings["webdeck.empty", ["host": deck.hostName]])
            } else if deck.status == .outdated {
                Text(strings["ios.outdated"])
            } else {
                ProgressView()
                Text(strings["webdeck.connecting"])
                Text(strings["webdeck.connecting.hint"]).font(.body).foregroundStyle(palette.muted.color)
            }
        }
        .font(.title3.weight(.semibold)).multilineTextAlignment(.center).foregroundStyle(palette.text.color).padding(32).frame(maxWidth: 520)
    }
}

/// A question of Claude, over the page (docs/CLAUDE-QUESTIONS.md). All its texts come from the computer.
struct QuestionView: View {
    let deck: Deck
    let question: DPQuestion
    let metrics: Metrics
    let palette: Palette

    var body: some View {
        let large = !metrics.phone
        VStack(alignment: .leading, spacing: large ? 18 : 12) {
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Text(question.title).font(large ? .title2.bold() : .headline)
                    Text(question.source).font(.subheadline).foregroundStyle(palette.muted.color)
                }
                Spacer()
                if !question.next.isEmpty { key(question.next, .next, palette.neutral, wide: false) }
                key(question.back, .close, palette.neutral, wide: false)
            }
            Text(question.text).font(large ? .largeTitle.weight(.semibold) : .title2.weight(.semibold)).minimumScaleFactor(0.45)
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .leading)
            let keys = metrics.upright ? AnyLayout(VStackLayout(spacing: 12)) : AnyLayout(HStackLayout(spacing: 12))
            keys {
                ForEach(Array(question.answers.prefix(2).enumerated()), id: \.offset) { index, answer in
                    key(answer, index == 0 ? .first : .second, index == 0 ? 0x30D158 : palette.neutral, wide: true)
                }
                if question.answers.isEmpty, !question.open.isEmpty { key(question.open, .open, 0x0A84FF, wide: true) }
            }
            .opacity(deck.questionWaiting ? 0.4 : 1)
        }
        .foregroundStyle(palette.text.color)
        .padding(.horizontal, max(24, metrics.header.minX - (metrics.upright ? 0 : metrics.strip)))
        .padding(.top, max(24, metrics.header.minY + 12)).padding(.bottom, 32)
        .frame(width: metrics.size.width, height: metrics.size.height).background(palette.ground.color)
    }

    private func key(_ text: String, _ action: DPQuestionAction, _ color: RGB, wide: Bool) -> some View {
        Button { deck.answer(action) } label: {
            Text(text).font(wide ? .title3.weight(.semibold) : .body.weight(.semibold)).lineLimit(2).minimumScaleFactor(0.7)
                .padding(.horizontal, 20).frame(maxWidth: wide ? .infinity : nil, minHeight: wide ? (metrics.phone ? 64 : 96) : 44)
                .foregroundStyle(color == palette.neutral ? palette.text.color : color.brightness > 130 ? .black : .white)
                .background(color.color, in: RoundedRectangle(cornerRadius: wide ? 24 : 22, style: .continuous))
        }
        .buttonStyle(Pressable())
    }
}

struct Pressable: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label.scaleEffect(configuration.isPressed ? 0.95 : 1)
            .animation(configuration.isPressed ? .easeOut(duration: 0.08) : .spring(response: 0.3, dampingFraction: 0.6), value: configuration.isPressed)
    }
}
