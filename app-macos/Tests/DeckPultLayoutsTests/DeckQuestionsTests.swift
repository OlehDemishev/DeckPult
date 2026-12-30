@testable import DeckPultLayouts
import DeckPultLink
import DeckPultProtocol
import Foundation
import Testing

/// Stands in for Claude's window: which session it shows, and what was pressed there.
@MainActor
private final class StandInWindow: ClaudeWindow {
    struct NotInView: Error {}
    var view: String?
    var known: Set<String> = ["alpha", "beta"]
    var pressed: [String] = []
    var watched: [Bool] = []
    func setWatching(_ on: Bool) { watched.append(on) }
    /// Another session comes into view between the last look and the press.
    var switchBeforePress: String?

    func sessionInView() async -> String? { view }
    func canOpen(_ sessionId: String) async -> Bool { known.contains(sessionId) }
    func open(_ sessionId: String) async throws { view = sessionId }
    func press(_ answer: Int, of question: ClaudeQuestion) async throws {
        if let other = switchBeforePress { view = other }
        guard view == question.sessionId else { throw NotInView() }
        pressed.append("\(question.sessionId)/\(answer)")
    }
}

@MainActor
@Suite(.serialized, .timeLimit(.minutes(2))) struct DeckQuestionsTests {
    @MainActor
    private final class Rig {
        let registry = DeviceRegistry(identity: testIdentity, autoTick: false)
        let deck = FakeDeck(deviceId: "dp-feedface0001")
        let window = StandInWindow()
        let questions: DeckQuestions

        init(capable: Bool = true) async {
            questions = DeckQuestions(
                registry: registry, window: window,
                texts: .init(title: "Claude", back: "Back", next: "Next", open: "Open", elsewhere: "elsewhere", notSent: "Not sent"),
                interval: .milliseconds(20), patience: .milliseconds(300), linger: .milliseconds(150)
            ) { _ in ["claude", "requests"] }
            deck.hello.capabilities.questions = capable
            questions.start()
            deck.connect(registry, kind: .usb)
            _ = await eventually { self.registry.devices.count == 1 && self.deck.bestLink != nil }
        }

        var shown: [DPQuestion] {
            deck.received.compactMap { if case .question(let q)? = $0.body { q } else { nil } }
        }

        func press(_ id: String, _ action: DPQuestionAction) {
            deck.send(.questionAnswer(.with { $0.id = id; $0.action = action }), on: deck.bestLink!)
        }
    }

    private let merge = ClaudeQuestion(id: "q1", sessionId: "alpha", project: "Rufiro", text: "Merge it?",
                                       answers: [.init(text: "Merge", label: "", action: "merge"), .init(text: "Not yet", label: "Not yet", action: "")])
    private let goOn = ClaudeQuestion(id: "q2", sessionId: "beta", project: "DeckPult", text: "Go on?",
                                      answers: [.init(text: "Yes", label: "Yes", action: "")])

    @Test func theSessionInViewGetsItsAnswer() async throws {
        let rig = await Rig()
        rig.window.view = "alpha"
        rig.questions.set([merge])
        #expect(await eventually { rig.shown.last?.answers.isEmpty == false })
        let q = try #require(rig.shown.last)
        #expect(q.id == "q1" && q.source == "Rufiro" && q.answers == ["Merge", "Not yet"] && q.open.isEmpty && q.next.isEmpty)
        #expect(q.pageIds == ["claude", "requests"] && !q.show)

        rig.press("q1", .second)
        #expect(await eventually { rig.window.pressed == ["alpha/1"] })
        rig.press("q1", .first)  // a second answer to the same question
        rig.questions.set([])
        #expect(await eventually { rig.shown.last?.id.isEmpty == true })
        #expect(rig.window.pressed == ["alpha/1"])
        rig.press("q1", .first)  // too late
        try await Task.sleep(for: .milliseconds(100))
        #expect(rig.window.pressed == ["alpha/1"])
    }

    @Test func anotherSessionIsOpenedFirst() async throws {
        let rig = await Rig()
        rig.questions.set([merge])
        #expect(await eventually { rig.shown.last?.open == "Open" })
        #expect(rig.shown.last?.answers.isEmpty == true && rig.shown.last?.source == "Rufiro · elsewhere")
        rig.press("q1", .first)  // no such key on the deck now
        rig.press("q1", .open)
        #expect(await eventually { rig.shown.last?.answers == ["Merge", "Not yet"] })
        #expect(rig.window.pressed.isEmpty)

        // The user goes to another session by hand: the answers go again.
        rig.window.view = "gamma"
        #expect(await eventually { rig.shown.last?.open == "Open" })
        // A session nobody can open: the question only, no key.
        rig.window.known = []
        #expect(await eventually { rig.shown.last?.open.isEmpty == true && rig.shown.last?.answers.isEmpty == true })
    }

    @Test func nothingIsPressedInAnotherSessionAndTheDeckSaysSo() async throws {
        let rig = await Rig()
        rig.window.view = "alpha"
        rig.window.switchBeforePress = "beta"
        rig.questions.set([merge])
        #expect(await eventually { rig.shown.last?.answers.isEmpty == false })
        rig.press("q1", .first)
        #expect(await eventually { rig.shown.last?.source == "Not sent" })
        #expect(rig.window.pressed.isEmpty && rig.shown.last?.answers.isEmpty == true)
    }

    @Test func anAnswerThatDoesNothingIsReported() async throws {
        let rig = await Rig()
        rig.window.view = "alpha"
        rig.questions.set([merge])
        #expect(await eventually { rig.shown.last?.answers.isEmpty == false })
        rig.press("q1", .first)
        #expect(await eventually { rig.shown.last?.source == "Not sent" })
        #expect(rig.window.pressed == ["alpha/0"] && rig.shown.last?.answers.count == 2)
    }

    @Test func severalQuestionsTakeTurns() async throws {
        let rig = await Rig()
        rig.window.view = "beta"
        rig.questions.set([merge, goOn])
        #expect(await eventually { rig.shown.last?.id == "q2" })
        #expect(rig.shown.last?.source == "DeckPult · 2/2" && rig.shown.last?.next == "Next")
        rig.press("q2", .next)
        #expect(await eventually { rig.shown.last?.id == "q1" && rig.shown.last?.open == "Open" })
        rig.window.view = nil
        await rig.questions.open(on: rig.deck.deviceId)
        #expect(await eventually { rig.shown.last?.show == true })
    }

    @Test func theWindowIsWatchedOnlyWhileAQuestionWaits() async throws {
        let rig = await Rig()
        try await Task.sleep(for: .milliseconds(60))
        #expect(rig.window.watched.isEmpty)
        rig.questions.set([merge])
        #expect(rig.window.watched == [true])
        // The next question follows at once: no off and on again.
        rig.questions.set([])
        rig.questions.set([goOn])
        try await Task.sleep(for: .milliseconds(250))
        #expect(rig.window.watched == [true])
        rig.questions.set([])
        #expect(await eventually { rig.window.watched == [true, false] })
        // The app quits while a question waits.
        rig.questions.set([merge])
        rig.questions.stop()
        #expect(rig.window.watched == [true, false, true, false])
        try await Task.sleep(for: .milliseconds(60))
        #expect(rig.window.watched.count == 4)
    }

    @Test func aDeckWithOlderFirmwareIsLeftAlone() async throws {
        let rig = await Rig(capable: false)
        rig.window.view = "alpha"
        rig.questions.set([merge])
        await rig.questions.open(on: rig.deck.deviceId)
        try await Task.sleep(for: .milliseconds(100))
        #expect(rig.shown.isEmpty && rig.window.watched.isEmpty)
    }

    @Test func textsFitTheDeck() {
        #expect(DeckQuestions.fit("Влить зелёное → сейчас? 🎉", 255) == "Влить зеленое сейчас?")
        let long = DeckQuestions.fit(String(repeating: "Ж", count: 300), 255)
        #expect(long.utf8.count <= 255 && long.hasSuffix("…"))
    }
}
