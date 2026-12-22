@testable import DeckPultLayouts
import Foundation
import Testing

@Suite struct ClaudeBoxTests {
    private func group(_ children: PageElement...) -> PageElement { PageElement(role: "AXGroup", children: children) }
    private func text(_ text: String) -> PageElement { PageElement(role: "AXStaticText", text: text) }
    private func button(_ text: String) -> PageElement { PageElement(role: "AXButton", text: text) }
    /// Numbered as the reader does it.
    private func page(_ children: PageElement...) -> PageElement {
        var next = 0
        func number(_ element: PageElement) -> PageElement {
            var one = element
            one.index = next
            next += 1
            one.children = one.children.map(number)
            return one
        }
        return number(PageElement(role: "AXWebArea", children: children))
    }

    private let question = ClaudeQuestion(id: "q", sessionId: "s", project: "p", text: "Merge `main` now?", answers: [
        .init(text: "Merge", label: "", action: "merge"), .init(text: "Not yet", label: "Not yet", action: ""),
    ])
    private func press(_ answer: Int, _ page: PageElement) -> String? { ClaudeBox.button(for: answer, of: question, in: page)?.text }

    @Test func findsTheAnswersOfThisQuestion() {
        let ask = group(text("Merge "), text("main"), text(" now?"))
        let box = page(group(text("An older message"), button("Copy")),
                       group(group(text("All green."), ask), group(button("Merge it"), button("Not yet")), button("Close")), button("Send"))
        #expect(press(0, box) == "Merge it" && press(1, box) == "Not yet" && press(2, box) == nil)
    }

    @Test func findsThemOnAPageWithoutGroups() {
        let chat = text(String(repeating: "word ", count: 500))
        #expect(press(1, page(chat, text("All green."), text("Merge main now?"), button("Merge it"), button("Not yet"))) == "Not yet")
        // Also when the conversation quotes the question.
        #expect(press(1, page(text("Merge main now?"), text("Merge main now?"), button("Merge it"), button("Not yet"))) == "Not yet")
    }

    @Test func pressesNothingThatDoesNotMatch() {
        let ask = text("Merge main now?"), both = group(button("Merge it"), button("Not yet"))
        #expect(press(0, page(group(ask, both))) == "Merge it")
        // Another question, one that only contains this one, other answers, an answer missing.
        #expect(press(1, page(group(text("Delete main now?"), both))) == nil)
        #expect(press(1, page(group(text("Merge main now? Or later?"), both))) == nil)
        #expect(press(1, page(group(ask, group(button("Archive session"), button("Not yet"))))) == nil)
        #expect(press(1, page(group(ask, button("Not yet")))) == nil)
        // The same box twice, and a button twice.
        #expect(press(1, page(group(ask, both), group(ask, both))) == nil)
        #expect(press(1, page(group(ask, both, button("Not yet")))) == nil)
        // The question is quoted in the conversation, far from a box that asks something else.
        let chat = group(text(String(repeating: "word ", count: 200)))
        #expect(press(1, page(group(ask), chat, group(text("Delete it?"), both))) == nil)
    }

    @Test func sessionsAreFoundByTheirFiles() throws {
        let root = FileManager.default.temporaryDirectory.appending(path: "claude-\(UUID().uuidString)", directoryHint: .isDirectory)
        defer { try? FileManager.default.removeItem(at: root) }
        let folder = root.appending(path: "a/b", directoryHint: .isDirectory)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        let one = "local_00000000-0000-4000-8000-000000000001", two = "local_00000000-0000-4000-8000-000000000002"
        func write(_ id: String, _ code: String, _ time: Double) throws {
            let file = folder.appending(path: "\(id).json", directoryHint: .notDirectory)
            try Data(#"{"sessionId":"\#(id)","cliSessionId":"\#(code)","title":"x"}"#.utf8).write(to: file)
            try FileManager.default.setAttributes([.modificationDate: Date(timeIntervalSince1970: time)], ofItemAtPath: file.path)
        }
        try write(one, "alpha", 1)
        try write(two, "beta", 1)
        let sessions = ClaudeSessions(root: root)
        #expect(sessions.codeId(of: one) == "alpha" && sessions.appId(of: "beta") == two)
        #expect(sessions.appId(of: "gamma") == nil && sessions.codeId(of: "../b/\(one)") == nil)
        try write(two, "alpha", 2)  // two files for one session: neither is proven
        #expect(sessions.appId(of: "beta") == nil && sessions.codeId(of: two) == "alpha" && sessions.appId(of: "alpha") == nil)

        #expect(ClaudeSessions.appId(inAddress: "https://claude.ai/epitaxy/\(one)?x=1") == one)
        #expect(ClaudeSessions.appId(inAddress: "https://claude.ai/epitaxy") == nil)
        #expect(ClaudeSessions.appId(inAddress: "https://example.com/epitaxy/\(one)") == nil)
    }
}
