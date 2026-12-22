using System.Text.Json;
using System.Text.Json.Nodes;

namespace DeckPult.Core.Plugins;

/// <summary>What a plugin waits on the user for (the <c>request</c> message of docs/PLUGINS.md), e.g. a Claude Code tool call.</summary>
public sealed record PluginRequest(string PluginId, string RequestId, string Title, string Source, string Detail, int Position, int Count)
{
    public const int MaxTitle = 120;
    public const int MaxSource = 120;
    public const int MaxDetail = 500;

    /// <summary>Null if the message names no request (nothing waits) or is not one.</summary>
    public static PluginRequest? FromJson(string pluginId, JsonObject? json)
    {
        if (json is null || Text(json, "id") is not { Length: > 0 and <= 64 } id || Text(json, "title") is not { Length: > 0 } title) return null;
        var count = Math.Clamp(Number(json, "count"), 1, 999);
        return new PluginRequest(pluginId, id, Cut(title, MaxTitle), Cut(Text(json, "source") ?? "", MaxSource),
            Cut(Text(json, "detail") ?? "", MaxDetail), Math.Clamp(Number(json, "position"), 1, count), count);
    }

    internal static string? Text(JsonObject json, string name) =>
        json[name] is JsonValue v && v.GetValueKind() == JsonValueKind.String ? v.GetValue<string>() : null;

    private static int Number(JsonObject json, string name) =>
        json[name] is JsonValue v && v.GetValueKind() == JsonValueKind.Number && v.TryGetValue<int>(out var n) ? n : 1;

    private static string Cut(string text, int max)
    {
        if (text.Length <= max) return text;
        // Never between the halves of one character, and visibly cut: this is what the user approves.
        max--;
        return text[..(char.IsHighSurrogate(text[max - 1]) ? max - 1 : max)] + "…";
    }
}
