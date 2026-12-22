using DeckPult.Protocol;

namespace DeckPult.Core.Actions;

/// <summary>What a program that announces its music or video does.</summary>
public enum PlayerState { Other, Playing, Paused }

/// <summary>What the strips beside a deck's grid show (D-051, docs/ARCHITECTURE.md "Side strips").</summary>
/// <param name="Volume">0 to 1, or null without an output.</param>
/// <param name="Media">Empty, <c>playing</c> or <c>paused</c>.</param>
public sealed record SideState(float? Volume, bool Muted, string Media);

public static class SideStrips
{
    /// <summary>Reserved page id of the strips' messages. No layout page can have it: ids have no "@".</summary>
    public const string PageId = "@side";
    public const string Volume = "volume";
    public const string Media = "media";
    public const string Lock = "lock";

    public static IReadOnlyList<TileUpdate> Updates(SideState state) =>
    [
        new TileUpdate { PageId = PageId, KeyId = Volume, Progress = state.Volume ?? -1, ToggleState = state.Muted },
        // The deck presses the music keys itself: Windows hands media keys to the player that announced itself last,
        // browsers included, so there is nothing for this app to do better.
        new TileUpdate { PageId = PageId, KeyId = Media, ValueText = state.Media, ToggleState = false },
    ];
}

/// <summary>
/// Which music is on. A pause keeps the music keys on the deck for a while, so that the same key can go on playing; a
/// player that was already paused when it was first seen does not count.
/// </summary>
public sealed class MediaTracker
{
    public static readonly TimeSpan PausedFor = TimeSpan.FromMinutes(5);

    private readonly Dictionary<string, DateTimeOffset?> _players = new(StringComparer.Ordinal); // null: plays now

    public string Update(IReadOnlyDictionary<string, PlayerState> players, DateTimeOffset now)
    {
        foreach (var gone in _players.Keys.Where(p => !players.ContainsKey(p)).ToList()) _players.Remove(gone);
        foreach (var (player, state) in players)
        {
            if (state == PlayerState.Playing) _players[player] = null;
            else if (state == PlayerState.Other) _players.Remove(player);
            else if (_players.TryGetValue(player, out var since) && since is null) _players[player] = now;
        }
        if (_players.ContainsValue(null)) return "playing";
        return _players.Values.Any(since => now - since < PausedFor) ? "paused" : "";
    }
}
