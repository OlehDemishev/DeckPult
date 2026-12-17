using System.Text;

namespace DeckPult.Core.Link;

/// <summary>Byte limits of the deck's fixed-size string fields (proto/deckpult.options; nanopb max_size includes the NUL).</summary>
public static class Utf8Text
{
    public const int MaxHostNameBytes = 63;
    public const int MaxAppVersionBytes = 23;
    public const int MaxSsidBytes = 32;
    public const int MaxPasswordBytes = 64;

    public static int ByteCount(string text) => Encoding.UTF8.GetByteCount(text);

    /// <summary>The longest prefix of <paramref name="text"/> that fits in <paramref name="maxBytes"/> UTF-8 bytes, cut between characters.</summary>
    public static string Truncate(string text, int maxBytes)
    {
        if (Encoding.UTF8.GetByteCount(text) <= maxBytes) return text;
        var bytes = 0;
        var chars = 0;
        foreach (var rune in text.EnumerateRunes())
        {
            if (bytes + rune.Utf8SequenceLength > maxBytes) break;
            bytes += rune.Utf8SequenceLength;
            chars += rune.Utf16SequenceLength;
        }
        return text[..chars];
    }
}
