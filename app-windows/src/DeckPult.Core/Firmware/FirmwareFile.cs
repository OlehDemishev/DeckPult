using System.Buffers.Binary;
using System.Globalization;
using System.Security.Cryptography;
using System.Text;

namespace DeckPult.Core.Firmware;

/// <summary>
/// An update file (docs/FIRMWARE-UPDATE.md, "Update file"): 192 bytes of signed header, then the image. The deck checks
/// the signature; here only what tells a whole file from a broken one.
/// </summary>
public sealed record FirmwareFile(byte[] Header, string BoardId, string Version, byte[] Image)
{
    public const int HeaderSize = 192;

    /// <summary>Null if these are not the first bytes of an update file.</summary>
    public static (string BoardId, string Version, int ImageSize)? ReadHeader(ReadOnlySpan<byte> data)
    {
        if (data.Length < HeaderSize || !data.StartsWith("DPFW"u8) || BinaryPrimitives.ReadUInt32LittleEndian(data[4..]) != 1)
            return null;
        var size = BinaryPrimitives.ReadUInt32LittleEndian(data[8..]);
        var board = Text(data[12..60]);
        var version = Text(data[60..84]);
        if (size is 0 or > int.MaxValue || board.Length == 0 || FirmwareVersion.Parse(version) is null) return null;
        return (board, version, (int)size);
    }

    public static FirmwareFile? Parse(byte[] data)
    {
        if (ReadHeader(data) is not { } header) return null;
        var image = data[HeaderSize..];
        if (image.Length != header.ImageSize || !SHA256.HashData(image).AsSpan().SequenceEqual(data.AsSpan(84, 32))) return null;
        return new FirmwareFile(data[..HeaderSize], header.BoardId, header.Version, image);
    }

    private static string Text(ReadOnlySpan<byte> field)
    {
        var end = field.IndexOf((byte)0);
        return Encoding.UTF8.GetString(end < 0 ? field : field[..end]);
    }
}

/// <summary>"1.2.3" or "1.2.3-anything", compared without the suffix, exactly as the deck does (fw_update.c).</summary>
public readonly record struct FirmwareVersion(int Major, int Minor, int Patch) : IComparable<FirmwareVersion>
{
    public static FirmwareVersion? Parse(string text)
    {
        var dash = text.IndexOf('-');
        var parts = (dash < 0 ? text : text[..dash]).Split('.');
        if (parts.Length != 3 || !parts.All(p => p.Length is >= 1 and <= 5 && p.All(char.IsAsciiDigit))) return null;
        var n = parts.Select(p => int.Parse(p, CultureInfo.InvariantCulture)).ToArray();
        return new FirmwareVersion(n[0], n[1], n[2]);
    }

    public int CompareTo(FirmwareVersion other) =>
        (Major, Minor, Patch).CompareTo((other.Major, other.Minor, other.Patch));
}

/// <summary>The update files that came with the app, one per board. No folder, no updates.</summary>
public sealed class FirmwareLibrary
{
    private readonly Dictionary<string, (string Version, string Path)> _entries = new(StringComparer.Ordinal);

    public FirmwareLibrary(string folder)
    {
        if (!Directory.Exists(folder)) return;
        foreach (var path in Directory.EnumerateFiles(folder, "*.dpfw"))
        {
            try
            {
                using var file = File.OpenRead(path);
                var header = new byte[FirmwareFile.HeaderSize];
                if (file.ReadAtLeast(header, header.Length, throwOnEndOfStream: false) == header.Length
                    && FirmwareFile.ReadHeader(header) is { } read)
                    _entries[read.BoardId] = (read.Version, path);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
            }
        }
    }

    public string? VersionFor(string boardId) => _entries.TryGetValue(boardId, out var e) ? e.Version : null;

    /// <summary>Null if there is none or the file is damaged.</summary>
    public FirmwareFile? FileFor(string boardId)
    {
        if (!_entries.TryGetValue(boardId, out var e)) return null;
        try
        {
            return FirmwareFile.Parse(File.ReadAllBytes(e.Path));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }
}
