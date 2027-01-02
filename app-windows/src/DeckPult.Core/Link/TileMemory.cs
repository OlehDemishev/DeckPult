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

    private readonly Dictionary<string, List<Page>> _staged = new(StringComparer.Ordinal);
    private readonly Dictionary<string, List<Page>> _pages = new(StringComparer.Ordinal);

    /// <summary>A page of the layout this computer last sent to the deck, or null.</summary>
    public Page? SentPage(string deviceId, string pageId)
    {
        lock (_gate) return _pages.GetValueOrDefault(deviceId)?.FirstOrDefault(p => p.PageId == pageId);
    }

    /// <summary>The values of a deck changed; raised outside the lock.</summary>
    public event Action<string>? Changed;

    /// <summary>A message that went to a deck.</summary>
    public void Remember(string deviceId, Envelope sent)
    {
        switch (sent.BodyCase)
        {
            case Envelope.BodyOneofCase.LayoutBegin:
                lock (_gate) _staged[deviceId] = [];
                return;
            case Envelope.BodyOneofCase.LayoutPage:
                lock (_gate)
                    if (_staged.TryGetValue(deviceId, out var pages) && sent.LayoutPage.Page is { } page) pages.Add(page.Clone());
                return;
            case Envelope.BodyOneofCase.LayoutCommit:
                Forget(deviceId);
                lock (_gate)
                    if (_staged.Remove(deviceId, out var staged)) _pages[deviceId] = staged;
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
        {
            _pages.Remove(deviceId);
            if (!_decks.Remove(deviceId)) return;
        }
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
