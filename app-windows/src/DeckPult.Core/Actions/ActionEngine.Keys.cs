using DeckPult.Protocol;
using Google.Protobuf.Collections;

namespace DeckPult.Core.Actions;

// Keys of decks that are no keyboards (the web deck): this computer presses them, as the Mac app does.
public sealed partial class ActionEngine
{
    private readonly HashSet<string> _keyToggles = new(StringComparer.Ordinal);
    private Task _typing = Task.CompletedTask;

    /// <summary>
    /// Runs the keys of a tile or swipe of a deck without USB and Bluetooth. They come from the pages this computer sent to
    /// it: the deck names only the tile. False if this press is something else.
    /// </summary>
    private bool PressKeys(string deviceId, string pageId, string keyId)
    {
        if (_links.Find(deviceId)?.Hello.Capabilities is not { UsbHid: false, Ble: false }
            || _links.SentPage(deviceId, pageId) is not { } page) return false;
        if (page.Tiles.FirstOrDefault(t => t.KeyId == keyId) is { } tile)
        {
            if (tile.Kind == TileKind.Hid) Type(tile.HidActions, tile.DelaysMs);
            else if (tile.Kind == TileKind.Toggle && (tile.HidActions.Count > 0 || tile.ToggleOn?.HidActions.Count > 0))
            {
                var key = $"{deviceId}/{pageId}/{keyId}";
                bool on;
                lock (_gate)
                {
                    on = _keyToggles.Add(key);
                    if (!on) _keyToggles.Remove(key);
                }
                if (on) Type(tile.HidActions, tile.DelaysMs);
                else Type(tile.ToggleOn?.HidActions ?? [], tile.ToggleOn?.DelaysMs ?? []);
                _ = _links.SendTrackedAsync(deviceId, new Envelope
                {
                    TileUpdate = new TileUpdate { PageId = pageId, KeyId = keyId, ToggleState = on },
                });
            }
            else return false;
            return true;
        }
        var swipe = page.Swipes.FirstOrDefault(s => s.Action == SwipeAction.Hid
            && keyId == "swipe_" + s.Direction.ToString().ToLowerInvariant());
        if (swipe is null) return false;
        Type(swipe.HidActions, swipe.DelaysMs);
        return true;
    }

    private void Type(IEnumerable<HidAction> actions, RepeatedField<uint> delays)
    {
        var list = actions.Select(a => a.Clone()).ToList();
        var waits = delays.ToList();
        lock (_gate)
        {
            var before = _typing;
            // One press after another, as a keyboard types them.
            _typing = Task.Run(async () =>
            {
                await before.ConfigureAwait(false);
                for (var i = 0; i < list.Count; i++)
                {
                    try
                    {
                        await _executor.PressAsync(list[i]).ConfigureAwait(false);
                    }
                    catch (Exception)
                    {
                        // Never what it was: it can be a password.
                        return;
                    }
                    if (i < waits.Count && waits[i] > 0) await Task.Delay((int)Math.Min(waits[i], 10_000)).ConfigureAwait(false);
                }
            });
        }
    }
}
