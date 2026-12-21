import Foundation
import Observation

/// What a plugin waits on the user for (the `request` message), shown in the menu bar panel; e.g. a Claude Code tool
/// call. The panel answers it with `PluginHub.answer(_:allow:)`.
public struct PluginRequest: Sendable, Equatable, Identifiable {
    public var pluginId: String
    public var requestId: String
    public var title: String
    public var source: String
    public var detail: String
    public var position: Int
    public var count: Int
    /// When the plugin denies it by itself.
    public var expiresAt: Date

    public var id: String { "\(pluginId)/\(requestId)" }

    static let maxTitle = 120
    static let maxSource = 120
    static let maxDetail = 500

    /// Nil if the message names no request (the plugin has nothing waiting) or is not one.
    init?(pluginId: String, json: [String: JSONValue], now: Date) {
        guard let requestId = json["id"]?.stringValue, !requestId.isEmpty, requestId.count <= 64,
              let title = json["title"]?.stringValue, !title.isEmpty
        else { return nil }
        self.pluginId = pluginId
        self.requestId = requestId
        self.title = String(title.prefix(Self.maxTitle))
        source = String((json["source"]?.stringValue ?? "").prefix(Self.maxSource))
        detail = String((json["detail"]?.stringValue ?? "").prefix(Self.maxDetail))
        count = max(1, min(999, json["count"]?.integer(Int.self) ?? 1))
        position = max(1, min(count, json["position"]?.integer(Int.self) ?? 1))
        let left = max(0, min(24 * 3600 * 1000, json["expiresInMs"]?.integer(Int.self) ?? 0))
        expiresAt = now.addingTimeInterval(Double(left) / 1000)
    }
}

/// The requests waiting now, at most one per plugin, oldest plugin first.
@MainActor
@Observable
public final class PluginRequests {
    public private(set) var waiting: [PluginRequest] = []

    public init() {}

    func set(_ request: PluginRequest?, for pluginId: String) {
        if let request {
            if let index = waiting.firstIndex(where: { $0.pluginId == pluginId }) {
                waiting[index] = request
            } else {
                waiting.append(request)
            }
        } else {
            waiting.removeAll { $0.pluginId == pluginId }
        }
    }

    func remove(pluginIds: Set<String>) {
        waiting.removeAll { pluginIds.contains($0.pluginId) }
    }
}
