using System.Buffers.Binary;
using System.Security.Cryptography;

namespace DeckPult.Core.Layouts;

/// <summary>Icon files and their ids (docs/EDITOR.md, "Icons").</summary>
public static class IconFile
{
    /// <summary>Largest piece of an icon in one <c>IconChunk</c>.</summary>
    public const int ChunkBytes = 4096;

    public const int HeaderBytes = 12;
    public const int MaxSide = 128;
    public const int MaxColors = 256;
    public const int MaxBytes = HeaderBytes + 4 * MaxColors + MaxSide * MaxSide;

    /// <summary>Uploaded icon: <c>i-</c> and 20 lower-case hex digits (the start of the SHA-256 of the file).</summary>
    public static bool IsUploadedId(string? id) =>
        id is { Length: 22 } && id.StartsWith("i-", StringComparison.Ordinal) && id.Skip(2).All(IsLowerHex);

    /// <summary>Built-in icon of the firmware: <c>sym:</c> and a name.</summary>
    public static bool IsBuiltInId(string? id) => id is { Length: > 4 } && id.StartsWith("sym:", StringComparison.Ordinal);

    /// <summary>The id of an icon file: <c>i-</c> + the first 10 bytes of its SHA-256 in lower-case hex.</summary>
    public static string IdOf(ReadOnlySpan<byte> file)
    {
        Span<byte> hash = stackalloc byte[32];
        SHA256.HashData(file, hash);
        return "i-" + Convert.ToHexString(hash[..10]).ToLowerInvariant();
    }

    /// <summary>What is wrong with an icon file, or null if it is a valid one.</summary>
    public static string? Problem(ReadOnlySpan<byte> file)
    {
        if (file.Length < HeaderBytes) return "shorter than its header";
        if (file[0] != 'D' || file[1] != 'P' || file[2] != 'I' || file[3] != '1') return "not an icon file";
        int width = BinaryPrimitives.ReadUInt16LittleEndian(file[4..]);
        int height = BinaryPrimitives.ReadUInt16LittleEndian(file[6..]);
        int colors = BinaryPrimitives.ReadUInt16LittleEndian(file[8..]);
        int reserved = BinaryPrimitives.ReadUInt16LittleEndian(file[10..]);
        if (width is < 1 or > MaxSide || height is < 1 or > MaxSide) return $"size {width}x{height}";
        if (colors is < 1 or > MaxColors) return $"{colors} colours";
        if (reserved != 0) return "reserved field is not 0";
        var pixels = HeaderBytes + 4 * colors;
        if (file.Length != pixels + width * height) return $"wrong length {file.Length}";
        foreach (var index in file[pixels..])
            if (index >= colors) return "pixel outside the palette";
        return null;
    }

    /// <summary>What is wrong with an icon file received or stored under <paramref name="id"/>, or null.</summary>
    public static string? Problem(string id, ReadOnlySpan<byte> file)
    {
        if (!IsUploadedId(id)) return "not an uploaded icon id";
        return Problem(file) ?? (IdOf(file) == id ? null : "content does not fit the id");
    }

    private static bool IsLowerHex(char c) => c is >= '0' and <= '9' or >= 'a' and <= 'f';
}
