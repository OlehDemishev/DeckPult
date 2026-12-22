using DeckPult.Protocol;

namespace DeckPult.Core.Link;

/// <summary>Turns a deck's screen off now, as its own "screen off" key does, or wakes it (<c>ScreenPower</c>, D-029).</summary>
public static class DeckScreen
{
    /// <summary>A deck with other protocol firmware takes no messages but the greeting.</summary>
    public static bool CanSet(DeckSnapshot? deck) => deck is { VersionMismatch: false };

    /// <summary>
    /// Nothing is kept: a touch on the deck wakes it as well. Older firmware answers that it does not know the message.
    /// False if there is no such deck or the message was not sent.
    /// </summary>
    public static async Task<bool> SetAsync(IDeckLinks links, string deviceId, bool on)
    {
        if (!CanSet(links.Find(deviceId))) return false;
        var sent = await links.SendTrackedAsync(deviceId, new Envelope { ScreenPower = new ScreenPower { On = on } }).ConfigureAwait(false);
        return sent.Result == SendResult.Sent;
    }
}
