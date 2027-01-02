using System.Text;
using System.Text.Json.Nodes;

namespace DeckPult.Core.Plugins;

/// <summary>
/// A question an agent waits with, as the Claude Code plugin reports it (D-071). On Windows it is only shown: nothing here
/// presses buttons in another app's window, so the answers the plugin may name are left out.
/// </summary>
public sealed record AgentQuestion(string Id, string Agent, string Source, string Text)
{
    public static AgentQuestion? FromJson(JsonObject? json)
    {
        if (json is null) return null;
        var id = PluginRequest.Text(json, "id");
        var text = PluginRequest.Text(json, "text");
        if (id is null || Encoding.UTF8.GetByteCount(id) is < 1 or > 23 || string.IsNullOrEmpty(text)) return null;
        return new AgentQuestion(id, PluginRequest.Text(json, "agent") ?? "claude", PluginRequest.Text(json, "project") ?? "", text);
    }
}
