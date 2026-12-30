/// One element of a page as macOS accessibility describes it. Lives only while a press is checked; never stored or logged.
struct PageElement {
    var role: String
    /// Static text: its text. Button: its name.
    var text: String = ""
    var children: [PageElement] = []
    /// Its place among the elements read, to find it again for the press.
    var index = 0

    /// All text under this element, buttons left out.
    var plainText: String { role == "AXButton" ? "" : text + children.map(\.plainText).joined() }
}

/// Finds the button of an answer in Claude's question box. Anything that does not match exactly gives nil.
enum ClaudeBox {
    /// The names Claude's app gives its own buttons (English and German; read from Claude's app on 2026-12-22). With
    /// Claude in another language such a button is not found, and nothing is pressed.
    static let ownButtons: [String: [String]] = [
        "commit": ["Commit changes", "Änderungen committen"],
        "create_pr": ["Create PR", "PR erstellen"],
        "merge": ["Merge it", "Merge es"],
        "fix_ci": ["Fix CI", "CI reparieren"],
        "address_comments": ["Address comments", "Kommentare umsetzen"],
        "resolve_conflicts": ["Fix merge conflicts", "Merge-Konflikte beheben"],
        "verify": ["Verify the changes", "Änderungen überprüfen"],
        "archive": ["Archive session", "Sitzung archivieren"],
        "new_session": ["New session", "Neue Sitzung"],
    ]
    /// Text there may be between the question and its buttons: the recap (300 characters at most) and small print.
    static let otherText = 600

    /// The button for `answer`: right after the question come all its answers, each once. The order on the page decides,
    /// not the nesting: engines leave out groups that mean nothing to a reader.
    static func button(for answer: Int, of question: ClaudeQuestion, in page: PageElement) -> PageElement? {
        let ask = plain(question.text), answers = question.answers.map(names)
        guard answers.indices.contains(answer), !ask.isEmpty else { return nil }
        var leaves: [PageElement] = [], ends: [Int] = []
        collect(page, ask: ask, leaves: &leaves, ends: &ends)
        var found: PageElement?
        for end in ends {
            var buttons: [PageElement] = [], between = 0
            for leaf in leaves[end...] {
                if leaf.role == "AXButton" { buttons.append(leaf) } else { between += plain(leaf.text).count }
                if between > otherText { break }
            }
            let hits = answers.map { names in buttons.filter { names.contains(plain($0.text)) } }
            if hits.contains(where: { $0.count > 1 }) { return nil }
            let picked = hits.compactMap(\.first)
            guard picked.count == answers.count, Set(picked.map(\.index)).count == picked.count else { continue }
            if let found, found.index != picked[answer].index { return nil }
            found = picked[answer]
        }
        return found
    }

    /// Texts and buttons in the order of the page, and after how many of them the question ends, wherever it stands. An
    /// element counts if its whole text is the question, not if it only quotes it.
    private static func collect(_ element: PageElement, ask: String, leaves: inout [PageElement], ends: inout [Int]) {
        if element.role == "AXButton" { return leaves.append(element) }
        if !element.text.isEmpty { leaves.append(element) }
        for child in element.children { collect(child, ask: ask, leaves: &leaves, ends: &ends) }
        if ends.last != leaves.count, plain(element.plainText) == ask { ends.append(leaves.count) }
    }

    private static func names(_ answer: ClaudeQuestion.Answer) -> [String] {
        (answer.action.isEmpty ? [answer.label] : ownButtons[answer.action] ?? []).map(plain)
    }

    /// Without what a page may set differently: spaces, line breaks and Markdown signs.
    private static func plain(_ text: String) -> String {
        String(text.precomposedStringWithCanonicalMapping.filter { !$0.isWhitespace && $0 != "`" && $0 != "*" })
    }
}
