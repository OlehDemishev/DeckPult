import AppKit

/// The apps of the agents, opened from a question that only they can answer (docs/CLAUDE-QUESTIONS.md).
@MainActor
public enum AgentApp {
    struct NotFound: Error {}

    static let bundleIds = [
        "claude": ["com.anthropic.claudefordesktop"],
        "codex": ["com.openai.codex"],
        "antigravity": ["com.google.antigravity", "com.google.antigravity-ide"],
    ]

    /// A running one first, else the first installed one.
    public static func open(_ agent: String) throws {
        let ids = bundleIds[agent] ?? []
        if let running = ids.lazy.compactMap({ NSRunningApplication.runningApplications(withBundleIdentifier: $0).first }).first {
            running.activate()
            return
        }
        guard let url = ids.lazy.compactMap({ NSWorkspace.shared.urlForApplication(withBundleIdentifier: $0) }).first else {
            throw NotFound()
        }
        NSWorkspace.shared.openApplication(at: url, configuration: .init())
    }
}
