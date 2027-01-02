using DeckPult.Protocol;

namespace DeckPult.Core.Link;

/// <summary>
/// What each connected deck's tiles show from this computer (<c>TileUpdate</c>, later fields over earlier ones), for the
/// editor's preview. Forgotten when the deck forgets them: with a new layout, and when its last link ends. Thread-safe.
/// </summary>
public sealed class TileMemory
{
    private readonly object _gate = new();
    private readonly Dictionary<string, Dictionary<(string Page, string Key), TileUpdate>> _decks = new(StringComparer.Ordinal);

    /// <summary>The values of a deck changed; raised outside the lock.</summary>
    public event Action<string>? Changed;

    /// <summary>A message that went to a deck.</summary>
    public void Remember(string deviceId, Envelope sent)
    {
        if (sent.BodyCase == Envelope.BodyOneofCase.LayoutCommit)
        {
            Forget(deviceId);
            return;
        }
        // "@...": the deck's own panels, not tiles of the layout.
        if (sent.BodyCase != Envelope.BodyOneofCase.TileUpdate || sent.TileUpdate.PageId.StartsWith('@')) return;
        var update = sent.TileUpdate;
        lock (_gate)
        {
            if (!_decks.TryGetValue(deviceId, out var tiles)) _decks[deviceId] = tiles = [];
            var known = tiles.GetValueOrDefault((update.PageId, update.KeyId));
            var value = known?.Clone() ?? new TileUpdate { PageId = update.PageId, KeyId = update.KeyId };
            if (update.HasLabel) value.Label = update.Label;
            if (update.HasValueText) value.ValueText = update.ValueText;
            if (update.HasProgress) value.Progress = update.Progress;
            if (update.HasBgColor) value.BgColor = update.BgColor;
            if (update.HasIconId) value.IconId = update.IconId;
            if (update.HasToggleState) value.ToggleState = update.ToggleState;
            if (value.Equals(known)) return;
            tiles[(update.PageId, update.KeyId)] = value;
        }
        Changed?.Invoke(deviceId);
    }

    public void Forget(string deviceId)
    {
        lock (_gate)
            if (!_decks.Remove(deviceId)) return;
        Changed?.Invoke(deviceId);
    }

    /// <summary>A copy, by page and key.</summary>
    public IReadOnlyList<TileUpdate> For(string deviceId)
    {
        lock (_gate)
        {
            return _decks.TryGetValue(deviceId, out var tiles)
                ? tiles.OrderBy(t => t.Key.Page, StringComparer.Ordinal).ThenBy(t => t.Key.Key, StringComparer.Ordinal)
                    .Select(t => t.Value.Clone()).ToList()
                : [];
        }
    }
}
