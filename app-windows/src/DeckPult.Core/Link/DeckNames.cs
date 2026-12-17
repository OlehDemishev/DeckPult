namespace DeckPult.Core.Link;

/// <summary>
/// The default name of a deck, used until the user gives it one: the board id, with the end of the device id added
/// when two known decks share a board.
/// </summary>
public static class DeckNames
{
    public static string Display(DeckSnapshot deck, IReadOnlyCollection<DeckSnapshot> all) =>
        Default(deck.DeviceId, deck.Hello.BoardId, all.Select(d => d.Hello.BoardId));

    /// <param name="boardIdsOfAll">Board ids of every deck the name must be told apart from, this one included.</param>
    public static string Default(string deviceId, string? boardId, IEnumerable<string?> boardIdsOfAll)
    {
        if (string.IsNullOrWhiteSpace(boardId)) return deviceId;
        var shared = boardIdsOfAll.Count(b => b == boardId) > 1;
        return shared ? $"{boardId} ({Tail(deviceId)})" : boardId;
    }

    private static string Tail(string deviceId) => deviceId.Length <= 4 ? deviceId : deviceId[^4..];
}
