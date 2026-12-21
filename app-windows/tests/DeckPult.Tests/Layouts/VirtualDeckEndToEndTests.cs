using System.Diagnostics;
using System.Net;
using System.Security.Cryptography;
using System.Text;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;
using DeckPult.Protocol;
using static DeckPult.Tests.Layouts.Samples;

namespace DeckPult.Tests.Layouts;

/// <summary>Runs only where node and a built tools/virtual-deck are present (npm ci && npm run build there).</summary>
public sealed class VirtualDeckFactAttribute : FactAttribute
{
    public VirtualDeckFactAttribute()
    {
        if (VirtualDeckProcess.Find() is null) Skip = "node or a built tools/virtual-deck (npm ci && npm run build) not found";
    }
}

internal sealed class VirtualDeckProcess : IDisposable
{
    private readonly Process _process;
    private readonly StringBuilder _output = new();

    private VirtualDeckProcess(Process process) => _process = process;

    public string Output
    {
        get
        {
            lock (_output) return _output.ToString();
        }
    }

    /// <summary>node and tools/virtual-deck/dist/bin/deck.js with its node_modules, or null.</summary>
    public static (string Node, string Script)? Find()
    {
        string? script = null;
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir is not null; dir = dir.Parent)
        {
            var candidate = Path.Combine(dir.FullName, "tools", "virtual-deck", "dist", "bin", "deck.js");
            if (!File.Exists(candidate)) continue;
            if (Directory.Exists(Path.Combine(dir.FullName, "tools", "virtual-deck", "node_modules", "ws"))) script = candidate;
            break;
        }
        if (script is null) return null;
        var names = OperatingSystem.IsWindows() ? new[] { "node.exe" } : ["node"];
        foreach (var folder in (Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator))
            foreach (var name in names)
                if (folder.Length > 0 && File.Exists(Path.Combine(folder, name))) return (Path.Combine(folder, name), script);
        return null;
    }

    public static VirtualDeckProcess Start(int port, string keyFile, string deviceId)
    {
        var (node, script) = Find()!.Value;
        var start = new ProcessStartInfo(node)
        {
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            UseShellExecute = false,
        };
        foreach (var arg in new[] { script, "--url", $"ws://127.0.0.1:{port}/deck", "--key-file", keyFile, "--device-id", deviceId, "--board", "esp32-2424s012" })
            start.ArgumentList.Add(arg);
        var process = new Process { StartInfo = start };
        var deck = new VirtualDeckProcess(process);
        process.OutputDataReceived += (_, e) => deck.Append(e.Data);
        process.ErrorDataReceived += (_, e) => deck.Append(e.Data);
        process.Start();
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();
        return deck;
    }

    private void Append(string? line)
    {
        if (line is null) return;
        lock (_output) _output.AppendLine(line);
    }

    public void Dispose()
    {
        try
        {
            if (!_process.HasExited) _process.Kill(entireProcessTree: true);
            _process.WaitForExit(10_000);
        }
        catch (InvalidOperationException)
        {
        }
        _process.Dispose();
    }
}

/// <summary>The app's sync engine against the real virtual deck over an encrypted loopback Wi-Fi link.</summary>
public sealed class VirtualDeckEndToEndTests : IAsyncLifetime
{
    private const string DeviceId = "dp-0e2e0e2e0e2e";
    private static readonly TimeSpan Patience = TimeSpan.FromSeconds(60);
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "deckpult-tests", "e2e-" + Guid.NewGuid().ToString("N"));
    private readonly MemoryLinkKeyStore _keys = new();
    private readonly DeckRegistry _registry = new(NullLinkLog.Instance);
    private WifiHost? _wifi;
    private VirtualDeckProcess? _deck;

    public Task InitializeAsync()
    {
        Directory.CreateDirectory(_dir);
        return Task.CompletedTask;
    }

    public async Task DisposeAsync()
    {
        _deck?.Dispose();
        if (_wifi is not null) await _wifi.DisposeAsync();
        try
        {
            Directory.Delete(_dir, recursive: true);
        }
        catch (IOException)
        {
        }
    }

    private static async Task UntilAsync(Func<Task<bool>> condition, Func<string> diagnostics)
    {
        var deadline = DateTime.UtcNow + Patience;
        while (!await condition())
        {
            if (DateTime.UtcNow > deadline) throw new TimeoutException("not reached in time; deck said:\n" + diagnostics());
            await Task.Delay(10);
        }
    }

    /// <summary>The deck's sync state, or null while this app has not met the deck yet.</summary>
    private static async Task<SyncInfo?> SyncOf(LayoutSync sync)
    {
        try
        {
            return (await sync.GetLayoutAsync(DeviceId)).Sync;
        }
        catch (BridgeException ex) when (ex.Code == BridgeError.NotFound)
        {
            return null;
        }
    }

    [VirtualDeckFact]
    public async Task SendWithIconsThenReadItAllBackOnAnotherComputer()
    {
        var key = RandomNumberGenerator.GetBytes(32);
        _keys.Set(DeviceId, key);
        var keyFile = Path.Combine(_dir, "deck.key");
        await File.WriteAllTextAsync(keyFile, Convert.ToHexString(key).ToLowerInvariant());
        _wifi = new WifiHost(_keys, _registry, Link.TestData.Host, new NoServiceAdvertiser(), () => IPAddress.Loopback,
            new WifiServerOptions { BindAddress = IPAddress.Loopback, Ports = [0] }, TimeProvider.System, NullLinkLog.Instance);
        _wifi.Start();
        await UntilAsync(() => Task.FromResult(_wifi.Port is not null), () => "");

        var (bigId, bigData) = BigIcon;
        var (smallId, smallData) = SmallIcon;
        LayoutState? lastState = null;
        _registry.MessageReceived += m =>
        {
            if (m.Envelope.BodyCase == Envelope.BodyOneofCase.LayoutState) Volatile.Write(ref lastState, m.Envelope.LayoutState);
        };
        var store = new LayoutStore(Path.Combine(_dir, "first"), NullLinkLog.Instance);
        await using (var sync = new LayoutSync(_registry, store, _keys, TimeProvider.System, NullLinkLog.Instance))
        {
            sync.Start();
            _deck = VirtualDeckProcess.Start(_wifi.Port!.Value, keyFile, DeviceId);
            await UntilAsync(async () => (await sync.ListDevicesAsync()).Any(d => d.Connected), () => _deck.Output);
            await UntilAsync(async () => await SyncOf(sync) == SyncInfo.None, () => _deck.Output);

            Assert.Equal(bigId, await sync.PutIconAsync(bigData));
            Assert.Equal(smallId, await sync.PutIconAsync(smallData));
            var saved = await sync.SaveLayoutAsync(DeviceId, Layout(layoutId: "default", label: "End to end", icons: [bigId, smallId]).ToJson());
            await sync.SendLayoutAsync(DeviceId);
            await UntilAsync(async () => await SyncOf(sync) == new SyncInfo(SyncState.Synced), () => _deck.Output);
            Assert.Equal(1u, (await sync.GetLayoutAsync(DeviceId)).Layout!.Revision);
            Assert.Equal(saved.LayoutId, (await sync.GetLayoutAsync(DeviceId)).Layout!.LayoutId);
            // Icons follow the commit without changing the state; done when the deck lists none as missing.
            await UntilAsync(() => Task.FromResult(Volatile.Read(ref lastState) is { Revision: 1, MissingIcons.Count: 0 }), () => _deck.Output);
        }

        // Another computer (empty store) meets the deck: it reads pages and uploaded icons back.
        var other = new LayoutStore(Path.Combine(_dir, "second"), NullLinkLog.Instance);
        await using (var sync = new LayoutSync(_registry, other, _keys, TimeProvider.System, NullLinkLog.Instance))
        {
            sync.Start();
            _registry.CloseLinks(DeviceId, LinkKind.Wifi); // the deck reconnects and says LayoutState again
            await UntilAsync(async () => await SyncOf(sync) == new SyncInfo(SyncState.Synced), () => _deck.Output);
            var pulled = (await sync.GetLayoutAsync(DeviceId)).Layout!;
            Assert.Equal("End to end", pulled.Pages[0].Tiles[0].Label);
            Assert.Equal(Secret, pulled.Pages[0].Tiles[1].HidActions[0].Text);
            Assert.Equal(1u, pulled.Revision);
            Assert.Equal(bigData, other.ReadIcon(bigId));
            Assert.Equal(smallData, other.ReadIcon(smallId));
        }
    }
}
