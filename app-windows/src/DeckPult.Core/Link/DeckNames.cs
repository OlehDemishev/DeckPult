namespace DeckPult.Core.Link;

/// <summary>
/// The name shown for a deck. Hello has no user-chosen name yet, so it is the board id, with the end of the device id
/// added when two connected decks share a board.
/// </summary>
public static class DeckNames
{
    public static string Display(DeckSnapshot deck, IReadOnlyCollection<DeckSnapshot> all)
    {
        var board = deck.Hello.BoardId;
        if (string.IsNullOrWhiteSpace(board)) return deck.DeviceId;
        var shared = all.Count(d => d.Hello.BoardId == board) > 1;
        return shared ? $"{board} ({Tail(deck.DeviceId)})" : board;
    }

    private static string Tail(string deviceId) => deviceId.Length <= 4 ? deviceId : deviceId[^4..];
}
