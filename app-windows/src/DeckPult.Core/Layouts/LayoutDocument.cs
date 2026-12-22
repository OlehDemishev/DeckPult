using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using Google.Protobuf;

namespace DeckPult.Core.Layouts;

/// <summary>A layout that cannot be read or breaks the limits of docs/EDITOR.md. The message is English, for logs.</summary>
public sealed class LayoutException(string message) : Exception(message);

/// <summary>
/// One deck's layout document (docs/EDITOR.md, "Layout document"): <c>format</c> 1, <c>layoutId</c>, <c>revision</c>,
/// <c>startPageId</c>, <c>rotation</c> and the pages as <c>deckpult.v0.Page</c> in canonical proto3 JSON. Immutable.
/// </summary>
public sealed class LayoutDocument
{
    public const int CurrentFormat = 1;
    public const string DefaultLayoutId = "default";

    private static readonly JsonParser Parser = new(JsonParser.Settings.Default.WithIgnoreUnknownFields(false));
    private static readonly JsonFormatter Formatter = new(JsonFormatter.Settings.Default);
    private static readonly HashSet<string> Keys = ["format", "layoutId", "revision", "startPageId", "rotation", "wallpaper", "transition", "pages"];

    public LayoutDocument(string layoutId, uint revision, string startPageId, IReadOnlyList<Page> pages, uint rotation = 0,
                          string wallpaper = "", PageTransition transition = PageTransition.Unspecified)
    {
        LayoutId = layoutId;
        Revision = revision;
        StartPageId = startPageId;
        Rotation = rotation;
        Wallpaper = wallpaper;
        Transition = transition;
        Pages = pages.Select(p => p.Clone()).ToList();
        // A tile without a span takes one cell, as the deck and the editor show it: files, the editor and the deck all come
        // through here, so a layout that shows well can always be saved again.
        foreach (var tile in Pages.SelectMany(p => p.Tiles))
        {
            if (tile.ColSpan == 0) tile.ColSpan = 1;
            if (tile.RowSpan == 0) tile.RowSpan = 1;
        }
        ContentKey = ComputeContentKey();
    }

    public string LayoutId { get; }
    public uint Revision { get; }
    public string StartPageId { get; }
    /// <summary>How far the deck is turned clockwise from its native position: 0, 90, 180 or 270.</summary>
    public uint Rotation { get; }
    /// <summary>Abstract background wallpaper id (e.g. <c>wp:aurora</c>), or empty for solid dark.</summary>
    public string Wallpaper { get; }
    /// <summary>Page-switch animation style.</summary>
    public PageTransition Transition { get; }
    public IReadOnlyList<Page> Pages { get; }

    /// <summary>The content without id and revision, in one canonical text: equal text = equal layout.</summary>
    public string ContentKey { get; }

    public LayoutDocument With(string? layoutId = null, uint? revision = null) =>
        new(layoutId ?? LayoutId, revision ?? Revision, StartPageId, Pages, Rotation, Wallpaper, Transition);

    /// <summary>Ids of uploaded icons the layout uses, in the order of first use, without duplicates.</summary>
    public IReadOnlyList<string> UploadedIcons() => Pages
        .SelectMany(p => p.Tiles)
        .SelectMany(t => new[] { t.IconId, t.ToggleOn?.IconId ?? "" })
        .Where(IconFile.IsUploadedId)
        .Distinct(StringComparer.Ordinal)
        .ToList();

    /// <summary>Reads a document. Throws <see cref="LayoutException"/> for anything that is not one (an unknown
    /// <c>format</c> included); limits are checked by <see cref="LayoutRules"/>.</summary>
    public static LayoutDocument FromJson(JsonNode? node)
    {
        if (node is not JsonObject obj) throw new LayoutException("layout is not a JSON object");
        foreach (var (key, _) in obj)
            if (!Keys.Contains(key)) throw new LayoutException($"unknown field {key}");
        if (!TryUInt(obj["format"], out var format) || format != CurrentFormat)
            throw new LayoutException("unknown format");
        var layoutId = OptionalString(obj, "layoutId");
        var startPageId = OptionalString(obj, "startPageId");
        uint revision = 0;
        if (obj["revision"] is { } rev && !TryUInt(rev, out revision)) throw new LayoutException("revision is not a number");
        uint rotation = 0;
        if (obj["rotation"] is { } turn && !TryUInt(turn, out rotation)) throw new LayoutException("rotation is not a number");
        var wallpaper = OptionalString(obj, "wallpaper");
        var transition = ParseTransition(obj["transition"]);
        if (obj["pages"] is not JsonArray array) throw new LayoutException("pages is not a list");
        var pages = new List<Page>(array.Count);
        foreach (var item in array)
        {
            if (item is not JsonObject) throw new LayoutException("a page is not a JSON object");
            try
            {
                pages.Add(Parser.Parse<Page>(item.ToJsonString()));
            }
            catch (Exception ex) when (ex is InvalidProtocolBufferException or InvalidJsonException or FormatException
                                           or InvalidOperationException or OverflowException)
            {
                throw new LayoutException($"page {pages.Count} is not a Page ({ex.GetType().Name})");
            }
        }
        return new LayoutDocument(layoutId, revision, startPageId, pages, rotation, wallpaper, transition);
    }

    public static LayoutDocument FromJson(string text)
    {
        JsonNode? node;
        try
        {
            node = JsonNode.Parse(text);
        }
        catch (JsonException)
        {
            throw new LayoutException("not JSON");
        }
        return FromJson(node);
    }

    public JsonObject ToJson()
    {
        var pages = new JsonArray();
        foreach (var page in Pages) pages.Add(JsonNode.Parse(Formatter.Format(page)));
        return new JsonObject
        {
            ["format"] = CurrentFormat,
            ["layoutId"] = LayoutId,
            ["revision"] = Revision,
            ["startPageId"] = StartPageId,
            ["rotation"] = Rotation,
            ["wallpaper"] = Wallpaper,
            ["transition"] = FormatTransition(Transition),
            ["pages"] = pages,
        };
    }

    private string ComputeContentKey()
    {
        var text = new StringBuilder();
        text.Append(JsonSerializer.Serialize(StartPageId)).Append('\n')
            .Append(Rotation).Append('\n')
            .Append(JsonSerializer.Serialize(Wallpaper)).Append('\n')
            .Append((int)Transition).Append('\n');
        foreach (var page in Pages) text.Append(Formatter.Format(page)).Append('\n');
        return text.ToString();
    }

    private static PageTransition ParseTransition(JsonNode? node)
    {
        if (node is null) return PageTransition.Unspecified;
        if (node is JsonValue value && value.TryGetValue<string>(out var name))
        {
            return name switch
            {
                "" or "PAGE_TRANSITION_UNSPECIFIED" => PageTransition.Unspecified,
                "PAGE_TRANSITION_SLIDE" => PageTransition.Slide,
                "PAGE_TRANSITION_FADE" => PageTransition.Fade,
                "PAGE_TRANSITION_ZOOM" => PageTransition.Zoom,
                "PAGE_TRANSITION_NONE" => PageTransition.None,
                _ => throw new LayoutException($"unknown transition {name}"),
            };
        }
        if (TryUInt(node, out var raw) && raw <= (uint)PageTransition.None) return (PageTransition)raw;
        throw new LayoutException("transition is invalid");
    }

    private static string FormatTransition(PageTransition value) => value switch
    {
        PageTransition.Slide => "PAGE_TRANSITION_SLIDE",
        PageTransition.Fade => "PAGE_TRANSITION_FADE",
        PageTransition.Zoom => "PAGE_TRANSITION_ZOOM",
        PageTransition.None => "PAGE_TRANSITION_NONE",
        _ => "PAGE_TRANSITION_UNSPECIFIED",
    };

    private static string OptionalString(JsonObject obj, string key)
    {
        var node = obj[key];
        if (node is null) return "";
        if (node is JsonValue value && value.TryGetValue<string>(out var text)) return text;
        throw new LayoutException($"{key} is not a string");
    }

    internal static bool TryUInt(JsonNode? node, out uint result)
    {
        result = 0;
        if (node is not JsonValue value || value.GetValueKind() != JsonValueKind.Number) return false;
        // Through the text, so values made in code (JsonValue<int>) and parsed ones (JsonElement) read alike.
        if (!decimal.TryParse(value.ToJsonString(), System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var number)
            || number != decimal.Truncate(number) || number < 0 || number > uint.MaxValue)
            return false;
        result = (uint)number;
        return true;
    }
}

/// <summary>The limits of docs/EDITOR.md, "Layout document", checked again by the app (error <c>invalid_layout</c>).</summary>
public static class LayoutRules
{
    public const int MaxPages = 32;
    public const int MaxTilesPerPage = 64;
    public const int MaxIdBytes = 23;
    public const int MaxTextBytes = 47;
    public const int MaxGrid = 8;
    /// <summary>The deck's field sizes (proto/deckpult.options): icon ids 23 bytes, layout ids 39, at most 6 keys.</summary>
    public const int MaxIconIdBytes = 23;
    public const int MaxLayoutIdBytes = 39;
    public const int MaxHotkeyKeys = 6;

    /// <summary>What breaks the limits, or null.</summary>
    public static string? Problem(LayoutDocument layout)
    {
        if (Encoding.UTF8.GetByteCount(layout.LayoutId) > MaxLayoutIdBytes) return "layoutId too long";
        if (layout.Pages.Count is < 1 or > MaxPages) return $"{layout.Pages.Count} pages";
        if (layout.Rotation is not (0 or 90 or 180 or 270)) return $"rotation {layout.Rotation}";
        if (Encoding.UTF8.GetByteCount(layout.Wallpaper) > MaxIdBytes) return "wallpaper id too long";
        if (!Enum.IsDefined(layout.Transition)) return $"transition {layout.Transition}";
        var pageIds = new HashSet<string>(StringComparer.Ordinal);
        foreach (var page in layout.Pages)
        {
            if (!IsId(page.PageId)) return "bad page id";
            if (!pageIds.Add(page.PageId)) return "duplicate page id";
        }
        if (!pageIds.Contains(layout.StartPageId)) return "start page does not exist";
        for (var index = 0; index < layout.Pages.Count; index++)
        {
            if (PageProblem(layout.Pages[index], pageIds, index) is { } problem) return $"page {index}: {problem}";
        }
        return null;
    }

    private static string? PageProblem(Page page, HashSet<string> pageIds, int index)
    {
        if (TooLong(page.Name)) return "name too long";
        var gridSet = page.Cols != 0 || page.Rows != 0;
        if (gridSet && (page.Cols is < 1 or > MaxGrid || page.Rows is < 1 or > MaxGrid)) return "bad grid";
        if (page.Tiles.Count > MaxTilesPerPage) return "too many tiles";
        var tileIds = new HashSet<string>(StringComparer.Ordinal);
        var cells = new HashSet<(uint, uint)>();
        foreach (var tile in page.Tiles)
        {
            if (!IsId(tile.KeyId)) return "bad tile id";
            if (!tileIds.Add(tile.KeyId)) return "duplicate tile id";
            if (tile.ColSpan is < 1 or > 2 || tile.RowSpan is < 1 or > 2) return $"tile {tile.KeyId}: bad size";
            // With the grid left to the deck (0 x 0), tiles are checked against 8 x 8 (EDITOR.md).
            var (cols, rows) = gridSet ? (page.Cols, page.Rows) : ((uint)MaxGrid, (uint)MaxGrid);
            if ((ulong)tile.Col + tile.ColSpan > cols || (ulong)tile.Row + tile.RowSpan > rows)
                return $"tile {tile.KeyId}: outside the grid";
            for (var c = 0u; c < tile.ColSpan; c++)
            for (var r = 0u; r < tile.RowSpan; r++)
                if (!cells.Add((tile.Col + c, tile.Row + r))) return $"tile {tile.KeyId}: overlaps";
            if (TooLong(tile.Label) || TooLong(tile.ToggleOn?.Label)) return $"tile {tile.KeyId}: label too long";
            if (IconTooLong(tile.IconId) || IconTooLong(tile.ToggleOn?.IconId)) return $"tile {tile.KeyId}: icon id too long";
            if (tile.HidActions.Concat(tile.ToggleOn?.HidActions ?? []).Any(a => a.Hotkey is { } h && h.Keycodes.Count > MaxHotkeyKeys))
                return $"tile {tile.KeyId}: too many keys";
            if (tile.Kind == TileKind.Folder && tile.TargetPageId.Length > 0 && !pageIds.Contains(tile.TargetPageId))
                return $"tile {tile.KeyId}: folder target does not exist";
        }
        var swipeDirs = new HashSet<SwipeDirection>();
        foreach (var swipe in page.Swipes)
        {
            if (swipe.Direction == SwipeDirection.Unspecified || !swipeDirs.Add(swipe.Direction))
                return "bad or duplicate swipe direction";
            if (swipe.Action == SwipeAction.OpenPage && (swipe.TargetPageId.Length == 0 || !pageIds.Contains(swipe.TargetPageId)))
                return "swipe target does not exist";
            if (swipe.HidActions.Any(a => a.Hotkey is { } h && h.Keycodes.Count > MaxHotkeyKeys))
                return "swipe has too many keys";
        }
        // LINK.md rule 5, with the largest seq, ack and revision a LayoutPage can carry.
        var envelope = new Envelope
        {
            Seq = uint.MaxValue,
            Ack = uint.MaxValue,
            LayoutPage = new LayoutPage { Revision = uint.MaxValue, Index = (uint)index, Page = page },
        };
        if (envelope.CalculateSize() > LinkLimits.MaxEnvelopeBytes) return "page too large for one message";
        return null;
    }

    /// <summary>Page and tile ids: 1 to 23 bytes of A-Z a-z 0-9 _ -.</summary>
    public static bool IsId(string id) =>
        id.Length is >= 1 and <= MaxIdBytes && id.All(c => c is >= 'A' and <= 'Z' or >= 'a' and <= 'z' or >= '0' and <= '9' or '_' or '-');

    private static bool TooLong(string? text) => text is not null && Encoding.UTF8.GetByteCount(text) > MaxTextBytes;
    private static bool IconTooLong(string? id) => id is not null && Encoding.UTF8.GetByteCount(id) > MaxIconIdBytes;
}
