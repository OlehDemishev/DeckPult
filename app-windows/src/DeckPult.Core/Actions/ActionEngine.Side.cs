using DeckPult.Protocol;

namespace DeckPult.Core.Actions;

/// <summary>
/// The strips beside a deck's grid (D-051): volume, mute, lock and whether music is on. The computer is asked once a second
/// while a deck is connected, so changes made elsewhere, another output and a restarted audio service need no handling.
/// </summary>
public sealed partial class ActionEngine
{
    /// <summary>One reading and its messages at a time: a deck never ends on an older state.</summary>
    private readonly SemaphoreSlim _sideTurn = new(1, 1);
    private readonly MediaTracker _media = new();
    private SideState? _sideState;

    /// <summary>Sends the state to all decks if it changed.</summary>
    public async Task PollSideAsync()
    {
        if (!_links.Decks.Any(d => !d.VersionMismatch)) return;
        // The last one is still at it, e.g. on a slow link.
        if (!await _sideTurn.WaitAsync(0).ConfigureAwait(false)) return;
        await PublishSideAsync(null, force: false).ConfigureAwait(false);
    }

    /// <summary>To a deck that has just told its layout.</summary>
    private async Task SendSideStateAsync(string deviceId)
    {
        await _sideTurn.WaitAsync().ConfigureAwait(false);
        await PublishSideAsync(deviceId, force: true).ConfigureAwait(false);
    }

    /// <summary>Reads and sends; releases the turn the caller took. Never throws.</summary>
    /// <param name="deviceId">This deck gets the state in any case, the others only if it changed.</param>
    /// <param name="force">Without a <paramref name="deviceId"/>: all decks get it, changed or not.</param>
    private async Task PublishSideAsync(string? deviceId, bool force)
    {
        try
        {
            var state = await Task.Run(ReadSideState, _stopped.Token).ConfigureAwait(false);
            var changed = state != _sideState;
            _sideState = state;
            var to = _links.Decks
                .Where(d => !d.VersionMismatch && (changed || (force && (deviceId is null || d.DeviceId == deviceId))))
                .Select(d => d.DeviceId).ToList();
            // A deck with an older firmware answers UNKNOWN_PAGE and goes on without strips.
            await Task.WhenAll(to.Select(async deck =>
            {
                foreach (var update in SideStrips.Updates(state))
                    await _links.SendTrackedAsync(deck, new Envelope { TileUpdate = update }).ConfigureAwait(false);
            })).ConfigureAwait(false);
        }
        catch (Exception)
        {
            // Stopped, or not readable just now; the next round tries again.
        }
        finally
        {
            _sideTurn.Release();
        }
    }

    private SideState ReadSideState()
    {
        var level = _executor.ReadVolume();
        return new SideState(level is { } l ? Math.Clamp(l.Percent, 0, 100) / 100f : null, level?.Muted ?? false,
            _media.Update(_executor.ReadPlayers(), _time.GetUtcNow()));
    }

    private void SideKey(string keyId)
    {
        if (keyId != SideStrips.Lock) return;
        _ = Task.Run(() =>
        {
            try
            {
                _executor.LockScreen();
            }
            catch (Exception)
            {
                // Refused; the screen shows it.
            }
        });
    }

    private async Task TurnSideVolumeAsync(int delta, bool pressed)
    {
        await _volumeTurn.WaitAsync().ConfigureAwait(false);
        try
        {
            await Task.Run(() => pressed ? _executor.ToggleMute() : _executor.ChangeVolume(delta)).ConfigureAwait(false);
        }
        catch (Exception)
        {
            // Told to the deck below.
        }
        finally
        {
            _volumeTurn.Release();
        }
        // Also if nothing changed: the deck already shows the level it asked for.
        await _sideTurn.WaitAsync().ConfigureAwait(false);
        await PublishSideAsync(null, force: true).ConfigureAwait(false);
    }
}
