using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;
using DeckPult.Protocol;
using DeckPult.Tests.Link;

namespace DeckPult.Tests.Layouts;

/// <summary>A <see cref="LayoutSync"/> over a temporary data folder, a fake clock and a <see cref="FakeDeck"/>.</summary>
internal sealed class SyncHarness : IAsyncDisposable
{
    private readonly bool _ownsDirectory;

    private SyncHarness(string directory, bool ownsDirectory, FakeDeck deck, MemoryLinkKeyStore keys, RecordingLog log)
    {
        Directory = directory;
        _ownsDirectory = ownsDirectory;
        Deck = deck;
        Keys = keys;
        Log = log;
        Store = new LayoutStore(directory, log);
        Sync = new LayoutSync(deck, Store, keys, Time, log);
        Sync.SyncChanged += (id, sync) => { lock (SyncEvents) SyncEvents.Add((id, sync)); };
        Sync.LayoutChanged += (id, layout) => { lock (LayoutEvents) LayoutEvents.Add((id, layout)); };
        Sync.DevicesChanged += () => Interlocked.Increment(ref _devicesChanged);
    }

    private int _devicesChanged;

    public string Directory { get; }
    public FakeDeck Deck { get; }
    public MemoryLinkKeyStore Keys { get; }
    public RecordingLog Log { get; }
    public FakeTimeProvider Time { get; } = new();
    public LayoutStore Store { get; }
    public LayoutSync Sync { get; }
    public List<(string DeviceId, SyncInfo Sync)> SyncEvents { get; } = [];
    public List<(string DeviceId, LayoutDocument Layout)> LayoutEvents { get; } = [];
    public int DevicesChangedCount => Volatile.Read(ref _devicesChanged);
    public string Id => Deck.DeviceId;

    /// <summary>Starts a sync; <paramref name="seed"/> is written to the store first (the deck known from before).</summary>
    public static async Task<SyncHarness> StartAsync(FakeDeck? deck = null, DeckRecord? seed = null, string? directory = null,
        MemoryLinkKeyStore? keys = null)
    {
        var owns = directory is null;
        directory ??= Path.Combine(Path.GetTempPath(), "deckpult-tests", Guid.NewGuid().ToString("N"));
        deck ??= new FakeDeck();
        if (seed is not null) new LayoutStore(directory, NullLinkLog.Instance).SaveDeck(seed);
        var harness = new SyncHarness(directory, owns, deck, keys ?? new MemoryLinkKeyStore(), new RecordingLog());
        harness.Sync.Start();
        await harness.SettleAsync();
        return harness;
    }

    public Task SettleAsync() => Sync.SettleAsync();

    public async Task<SyncInfo> SyncAsync() => (await Sync.GetLayoutAsync(Id)).Sync;
    public async Task<LayoutDocument?> LayoutAsync() => (await Sync.GetLayoutAsync(Id)).Layout;

    public async Task ConnectAsync(LinkKind kind = LinkKind.Usb)
    {
        Deck.Connect(kind);
        await SettleAsync();
    }

    public async Task DisconnectAsync(LinkKind kind = LinkKind.Usb)
    {
        Deck.Disconnect(kind);
        await SettleAsync();
    }

    /// <summary>The deck's record as a fresh store reads it from disk.</summary>
    public DeckRecord? Stored() => new LayoutStore(Directory, NullLinkLog.Instance).LoadDecks().SingleOrDefault(r => r.DeviceId == Id);

    public List<Envelope.BodyOneofCase> ReceivedKinds() => Deck.Received.Select(e => e.BodyCase).ToList();

    public async ValueTask DisposeAsync()
    {
        await Sync.DisposeAsync();
        if (!_ownsDirectory) return;
        try
        {
            System.IO.Directory.Delete(Directory, recursive: true);
        }
        catch (IOException)
        {
        }
    }
}

internal sealed class RecordingLog : ILinkLog
{
    private readonly List<string> _lines = [];

    public IReadOnlyList<string> Lines
    {
        get
        {
            lock (_lines) return _lines.ToList();
        }
    }

    public void Write(LogLevel level, string message)
    {
        lock (_lines) _lines.Add($"{level} {message}");
    }
}

/// <summary>Layouts and icons for the tests.</summary>
internal static class Samples
{
    public const string LayoutA = "0b0c6c7e-6f0e-4a6e-9a6b-0f6f2a1f4d55";
    public const string LayoutB = "6d1b3f6e-2a8c-4c55-9b0e-8f1d2c3b4a59";
    public const string Secret = "secret text action";

    private static readonly Lazy<IReadOnlyList<(string Id, byte[] Data)>> Good = new(() =>
        System.IO.Directory.GetFiles(IconsDirectory("good"), "*.dpi").Order(StringComparer.Ordinal)
            .Select(path => (Path.GetFileName(path)[..22], File.ReadAllBytes(path))).ToList());

    public static IReadOnlyList<(string Id, byte[] Data)> GoodIcons => Good.Value;

    /// <summary>An icon of more than three chunks.</summary>
    public static (string Id, byte[] Data) BigIcon => GoodIcons.First(i => i.Data.Length > 3 * IconFile.ChunkBytes);

    public static (string Id, byte[] Data) SmallIcon => GoodIcons.First(i => i.Data.Length < IconFile.ChunkBytes);

    public static string IconsDirectory(string kind)
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            var candidate = Path.Combine(dir.FullName, "tests", "icons", kind);
            if (System.IO.Directory.Exists(candidate)) return candidate;
        }
        throw new DirectoryNotFoundException("tests/icons not found");
    }

    /// <summary>Two pages; the first uses the icons (twice each), a built-in icon and a text action.</summary>
    public static List<Page> Pages(string label = "Hello", params string[] icons)
    {
        var home = new Page { PageId = "home", Name = "Home", Cols = 5, Rows = 3, Mode = PageMode.Grid };
        home.Tiles.Add(Tile("sym", 0, 0, "sym:play", label));
        home.Tiles.Add(new Tile
        {
            KeyId = "text", Col = 1, Row = 0, ColSpan = 1, RowSpan = 1, Kind = TileKind.Hid, Label = "Type",
            HidActions = { new HidAction { Text = Secret } },
        });
        home.Tiles.Add(new Tile { KeyId = "open", Col = 2, Row = 0, ColSpan = 1, RowSpan = 1, Kind = TileKind.Folder, TargetPageId = "two" });
        var cell = 0u;
        for (var i = 0; i < icons.Length; i++)
        {
            home.Tiles.Add(Tile($"a{i}", cell % 5, 1 + cell / 5, icons[i])); cell++;
            home.Tiles.Add(Tile($"b{i}", cell % 5, 1 + cell / 5, icons[i])); cell++;
        }
        var two = new Page { PageId = "two", Name = "Two" };
        two.Tiles.Add(new Tile { KeyId = "back", ColSpan = 1, RowSpan = 1, Kind = TileKind.Folder });
        return [home, two];
    }

    public static Tile Tile(string id, uint col, uint row, string icon, string label = "") =>
        new() { KeyId = id, Col = col, Row = row, ColSpan = 1, RowSpan = 1, Kind = TileKind.Hid, IconId = icon, Label = label };

    public static LayoutDocument Layout(string layoutId = LayoutA, uint revision = 1, string label = "Hello", params string[] icons) =>
        new(layoutId, revision, "home", Pages(label, icons));

    public static DeckRecord Record(string deviceId, LayoutDocument? layout, uint synced = 0, bool edited = false, bool sendRequested = false,
        Hello? hello = null) => new(deviceId)
        {
            Layout = layout,
            SyncedRevision = synced,
            Edited = edited,
            SendRequested = sendRequested,
            Hello = hello,
        };

    /// <summary>Puts a layout on the fake deck as if it had been committed there.</summary>
    public static void Install(FakeDeck deck, string layoutId, uint revision, string label = "On deck", params string[] icons)
    {
        deck.LayoutId = layoutId;
        deck.Revision = revision;
        deck.StartPageId = "home";
        deck.Pages = Pages(label, icons);
    }
}
