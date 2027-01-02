using System.ComponentModel;
using System.Diagnostics;
using System.Text;
using DeckPult.Core.Link;

namespace DeckPult.Core.Plugins;

/// <summary>
/// Runs the shared <c>plugin-host</c> (Node.js) as a child process: starts it, logs what it prints, notices when it ends
/// and starts it again a few times. The host ends when its stdin closes, which the system does however the app ends.
/// </summary>
public sealed class PluginHostProcess : IAsyncDisposable
{
    public const string NodeMissing = "node_missing";
    public const string HostMissing = "host_missing";
    public const string Crashed = "crashed";

    private const int MaxLine = 1000;
    private const int KeptLines = 50;
    /// <summary>The host gives its plugins two seconds to finish.</summary>
    private static readonly TimeSpan StopTimeout = TimeSpan.FromMilliseconds(2500);

    public sealed record Options(string? Node, string? Script)
    {
        /// <summary>Added to the app's own environment.</summary>
        public IReadOnlyDictionary<string, string> Environment { get; init; } = new Dictionary<string, string>();

        /// <summary>Pauses before each new start after the host ended by itself; after the last one it stays off.</summary>
        public IReadOnlyList<TimeSpan> RestartDelays { get; init; } = [TimeSpan.FromSeconds(1), TimeSpan.FromSeconds(5), TimeSpan.FromSeconds(30)];

        /// <summary>A host that ran this long gets all its restarts back.</summary>
        public TimeSpan StableAfter { get; init; } = TimeSpan.FromMinutes(1);
    }

    private readonly Options _options;
    private readonly ILinkLog _log;
    private readonly CancellationTokenSource _stopped = new();
    private readonly object _gate = new();
    private readonly Queue<string> _recent = new();
    private Task _running = Task.CompletedTask;

    public PluginHostProcess(Options options, ILinkLog log)
    {
        _options = options;
        _log = log;
    }

    /// <summary>Why no plugins are running, for the editor (<c>plugins.list</c>).</summary>
    public string? Problem { get; private set; }

    public int Starts { get; private set; }

    public int? ProcessId { get; private set; }

    /// <summary>The last lines the host printed.</summary>
    public IReadOnlyList<string> RecentOutput
    {
        get { lock (_gate) return _recent.ToList(); }
    }

    public void Start(int port, string token)
    {
        if (_options.Script is null) Fail(HostMissing, "plugin-host is not part of this build");
        else if (_options.Node is null) Fail(NodeMissing, "Node.js not found");
        else _running = RunAsync(_options.Node, _options.Script, port, token);
    }

    /// <summary>Ends the host: by closing its stdin, and if that does not help within 2.5 seconds, by force.</summary>
    public async ValueTask DisposeAsync()
    {
        _stopped.Cancel();
        await _running.ConfigureAwait(false);
    }

    private async Task RunAsync(string node, string script, int port, string token)
    {
        var restarts = 0;
        while (true)
        {
            var started = Stopwatch.StartNew();
            var reason = await RunOnceAsync(node, script, port, token).ConfigureAwait(false);
            if (_stopped.IsCancellationRequested) return;
            if (started.Elapsed >= _options.StableAfter) restarts = 0;
            if (restarts >= _options.RestartDelays.Count)
            {
                Fail(Crashed, $"plugin-host ended ({reason}), no further restart");
                return;
            }
            var delay = _options.RestartDelays[restarts++];
            Fail(Crashed, $"plugin-host ended ({reason}), restart in {delay.TotalSeconds:0.#} s");
            try
            {
                await Task.Delay(delay, _stopped.Token).ConfigureAwait(false);
            }
            catch (OperationCanceledException)
            {
                return;
            }
        }
    }

    /// <summary>Returns why it ended. Never throws.</summary>
    private async Task<string> RunOnceAsync(string node, string script, int port, string token)
    {
        var info = new ProcessStartInfo(node)
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardInput = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
        };
        info.ArgumentList.Add(script);
        foreach (var (name, value) in _options.Environment) info.Environment[name] = value;
        info.Environment["DECKPULT_PLUGIN_PORT"] = port.ToString(System.Globalization.CultureInfo.InvariantCulture);
        info.Environment["DECKPULT_PLUGIN_TOKEN"] = token;
        info.Environment["DECKPULT_PLUGIN_LIFELINE"] = "stdin";
        using var process = new Process { StartInfo = info };
        try
        {
            process.Start();
        }
        catch (Exception ex) when (ex is Win32Exception or InvalidOperationException or IOException)
        {
            return $"cannot start: {ex.Message}";
        }
        Problem = null;
        Starts++;
        ProcessId = process.Id;
        _log.Write(LogLevel.Info, $"plugin-host started (pid {process.Id})");
        _ = LogLinesAsync(process.StandardOutput);
        _ = LogLinesAsync(process.StandardError);
        try
        {
            await process.WaitForExitAsync(_stopped.Token).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            await EndAsync(process).ConfigureAwait(false);
        }
        ProcessId = null;
        try
        {
            return $"exit code {process.ExitCode}";
        }
        catch (InvalidOperationException)
        {
            return "still ending";
        }
    }

    private static async Task EndAsync(Process process)
    {
        try
        {
            process.StandardInput.Close();
            using var limit = new CancellationTokenSource(StopTimeout);
            await process.WaitForExitAsync(limit.Token).ConfigureAwait(false);
        }
        catch (Exception ex) when (ex is OperationCanceledException or IOException)
        {
            try
            {
                process.Kill(entireProcessTree: true);
                process.WaitForExit(500);
            }
            catch (Exception gone) when (gone is InvalidOperationException or Win32Exception or NotSupportedException)
            {
                // Ended meanwhile.
            }
        }
    }

    /// <summary>Lines are limited, so a host that never ends one cannot fill the memory.</summary>
    private async Task LogLinesAsync(StreamReader from)
    {
        var line = new StringBuilder();
        var buffer = new char[4096];
        try
        {
            int count;
            while ((count = await from.ReadAsync(buffer).ConfigureAwait(false)) > 0)
            {
                foreach (var c in buffer.AsMemory(0, count).ToArray())
                {
                    if (c == '\n') Printed(line);
                    else if (line.Length < MaxLine) line.Append(c);
                }
            }
        }
        catch (Exception ex) when (ex is IOException or ObjectDisposedException or InvalidOperationException)
        {
            // The process is gone.
        }
        Printed(line);
    }

    private void Printed(StringBuilder line)
    {
        var text = line.ToString().TrimEnd();
        line.Clear();
        if (text.Length == 0) return;
        _log.Write(LogLevel.Info, $"plugin-host: {text}");
        lock (_gate)
        {
            _recent.Enqueue(text);
            if (_recent.Count > KeptLines) _recent.Dequeue();
        }
    }

    private void Fail(string problem, string detail)
    {
        Problem = problem;
        _log.Write(LogLevel.Error, $"no plugins: {detail}");
    }

    // ---- finding Node and the host ----

    /// <summary><c>node.exe</c> in the PATH, else where its installer puts it. Never in the current folder.</summary>
    public static string? FindNode()
    {
        var name = OperatingSystem.IsWindows() ? "node.exe" : "node";
        // A packaged app brings its own (D-049, scripts/package-windows.ps1); else the computer's.
        var folders = (Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator)
            .Select(f => f.Trim().Trim('"'))
            .Prepend(Path.Combine(AppContext.BaseDirectory, "node"))
            .Append(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), "nodejs"));
        return folders.Where(Path.IsPathFullyQualified).Select(f => Path.Combine(f, name)).FirstOrDefault(File.Exists);
    }

    /// <summary>The build copies <c>plugin-host/dist</c> next to the program.</summary>
    public static string? FindScript()
    {
        var script = Path.Combine(AppContext.BaseDirectory, "plugin-host", "dist", "plugin-host", "src", "index.js");
        return File.Exists(script) ? script : null;
    }
}
