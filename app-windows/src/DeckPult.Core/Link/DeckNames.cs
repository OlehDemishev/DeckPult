namespace DeckPult.Core.Link;

/// <summary>
/// The default name of a deck, used until the user gives it one (docs/EDITOR.md): "DeckPult " and the last four digits
/// of its device id in upper case, e.g. "DeckPult 3F2A" for dp-0c1d2e4f3f2a. The format is the i18n string
/// <c>shell.deck.default_name</c>; "DeckPult {suffix}" in every language today.
/// </summary>
public static class DeckNames
{
    public const string DefaultFormat = "DeckPult {suffix}";

    public static string Display(DeckSnapshot deck) => Default(deck.DeviceId);

    public static string Default(string deviceId, string format = DefaultFormat) =>
        Strings.Substitute(format, new Dictionary<string, string> { ["suffix"] = Suffix(deviceId) });

    private static string Suffix(string deviceId) =>
        (deviceId.Length <= 4 ? deviceId : deviceId[^4..]).ToUpperInvariant();
}
