using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;
using DeckPult.Core.Link;

namespace DeckPult.Core.Firmware;

/// <summary>One kind of board the app brings a complete image for (<c>scripts/build-board-images.sh</c>).</summary>
/// <param name="Chip">As esptool names it: "esp32s3".</param>
public sealed record BoardImage(
    string Id, string Name, string Chip, [property: JsonPropertyName("flash_mb")] int FlashMb, string File, string Sha256);

/// <summary>
/// The complete firmware for new boards that came with the app: unlike the update files these also hold the bootloader
/// and the partition table, and replace everything on the board. No folder, no boards.
/// </summary>
public sealed class BoardImages
{
    private static readonly JsonSerializerOptions Json = new() { PropertyNamingPolicy = JsonNamingPolicy.CamelCase };
    private readonly string _folder;

    public BoardImages(string folder)
    {
        _folder = folder;
        try
        {
            Boards = JsonSerializer.Deserialize<List<BoardImage>>(System.IO.File.ReadAllText(Path.Combine(folder, "boards.json")), Json) ?? [];
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException)
        {
            Boards = [];
        }
    }

    public IReadOnlyList<BoardImage> Boards { get; }

    /// <summary>The image, if it is there and whole.</summary>
    public string? PathOf(BoardImage board)
    {
        var path = Path.Combine(_folder, Path.GetFileName(board.File));
        try
        {
            using var file = System.IO.File.OpenRead(path);
            return Convert.ToHexString(SHA256.HashData(file)).Equals(board.Sha256, StringComparison.OrdinalIgnoreCase) ? path : null;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }
}

public enum FlashStage { Idle, Checking, KnownDeck, Erasing, Writing, Done, Failed }

public enum FlashProblem
{
    /// <summary>The board does not answer: not in download mode, or another program holds the port.</summary>
    NoAnswer,
    WrongChip,
    SmallFlash,
    /// <summary>Nothing in the app to write, or the file is damaged.</summary>
    NoImage,
    Interrupted,
}

public sealed record FlashState(FlashStage Stage, double Part = 0, string DeviceId = "", FlashProblem Problem = default)
{
    public bool IsRunning => Stage is FlashStage.Checking or FlashStage.Erasing or FlashStage.Writing;

    /// <summary>The key of the text for a failure.</summary>
    public string ProblemKey => "board.failed." + Problem switch
    {
        FlashProblem.NoAnswer => "no_answer",
        FlashProblem.WrongChip => "wrong_chip",
        FlashProblem.SmallFlash => "small_flash",
        FlashProblem.NoImage => "no_image",
        _ => "interrupted",
    };
}

/// <summary>Runs esptool with these arguments; tells its text as it comes. Null if it cannot run or takes too long.</summary>
public delegate Task<(int ExitCode, string Text)?> EsptoolRun(IReadOnlyList<string> arguments, Action<string>? onText, TimeSpan timeout);

/// <summary>
/// Puts DeckPult on a new board with esptool (D-043): asks the board what it is, then erases it and writes the image.
/// The Mac app's <c>BoardFlasher</c>.
/// </summary>
public sealed partial class BoardFlasher
{
    private readonly BoardImages _images;
    private readonly EsptoolRun _run;
    private readonly Func<bool, Task> _hold;
    private readonly Func<string, bool> _isKnown;
    private readonly object _gate = new();
    private FlashState _state = new(FlashStage.Idle);

    /// <param name="hold">Keeps the app itself off the serial ports (true) and lets it look at them again (false).</param>
    /// <param name="isKnown">Whether a deck with this id has been used with this computer.</param>
    public BoardFlasher(BoardImages images, EsptoolRun run, Func<bool, Task> hold, Func<string, bool> isKnown)
    {
        _images = images;
        _run = run;
        _hold = hold;
        _isKnown = isKnown;
    }

    public event Action? Changed;

    public IReadOnlyList<BoardImage> Boards => _images.Boards;

    public FlashState State
    {
        get { lock (_gate) return _state; }
    }

    public void Reset()
    {
        if (!State.IsRunning) Set(new FlashState(FlashStage.Idle));
    }

    /// <summary>Erases the board on <paramref name="port"/> and installs DeckPult.</summary>
    /// <param name="replacing">The deck the user agreed to erase, after <see cref="FlashStage.KnownDeck"/>.</param>
    public async Task InstallAsync(BoardImage board, string port, string? replacing = null)
    {
        lock (_gate)
        {
            if (_state.IsRunning) return;
            _state = new FlashState(FlashStage.Checking);
        }
        Changed?.Invoke();
        if (_images.PathOf(board) is not { } image)
        {
            Set(Failed(FlashProblem.NoImage));
            return;
        }
        var held = false;
        var end = Failed(FlashProblem.Interrupted);
        try
        {
            await _hold(true).ConfigureAwait(false);
            held = true;
            end = await FlashAsync(board, port, image, replacing).ConfigureAwait(false);
        }
        finally
        {
            if (held) await _hold(false).ConfigureAwait(false);
            Set(end);
        }
    }

    private async Task<FlashState> FlashAsync(BoardImage board, string port, string image, string? replacing)
    {
        // Reads only. Nothing is erased before the board has proved to be the chosen kind.
        var found = await _run(["--port", port, "--after", "no-reset", "flash-id"], null, TimeSpan.FromSeconds(40)).ConfigureAwait(false);
        if (found is not { ExitCode: 0 } answer || Report(answer.Text) is not { } report) return Failed(FlashProblem.NoAnswer);
        FlashState? refusal =
            report.Chip != board.Chip ? Failed(FlashProblem.WrongChip)
            : report.FlashMb < board.FlashMb ? Failed(FlashProblem.SmallFlash)
            : _isKnown(report.DeviceId) && replacing != report.DeviceId ? new FlashState(FlashStage.KnownDeck, DeviceId: report.DeviceId)
            : null;
        if (refusal is not null)
        {
            // Back to its own firmware: the check left it waiting in its loader.
            await _run(["--port", port, "--after", "hard-reset", "read-mac"], null, TimeSpan.FromSeconds(40)).ConfigureAwait(false);
            return refusal;
        }

        Set(new FlashState(FlashStage.Erasing));
        var written = await _run(["--chip", board.Chip, "--port", port, "--baud", "460800", "--after", "hard-reset",
            "write-flash", "--erase-all", "0x0", image], Wrote, TimeSpan.FromMinutes(10)).ConfigureAwait(false);
        // esptool compares what is on the board with the file before it says so.
        return written is { ExitCode: 0 } done && done.Text.Contains("Hash of data verified", StringComparison.Ordinal)
            ? new FlashState(FlashStage.Done, DeviceId: report.DeviceId)
            : Failed(FlashProblem.Interrupted);
    }

    /// <summary>"Writing at 0x00010000 [███░░░]  12.3% 4096/33000 bytes..." -&gt; 0.123, the last one in the text.</summary>
    public static double? Progress(string text)
    {
        var last = Percent().Matches(text).LastOrDefault();
        return last is null ? null : double.Parse(last.Groups[1].Value, CultureInfo.InvariantCulture) / 100;
    }

    private void Wrote(string text)
    {
        if (Progress(text) is not { } part) return;
        var now = State;
        // Redrawn only when the shown number grows.
        if (now.Stage == FlashStage.Erasing || now.Stage == FlashStage.Writing && (int)(part * 100) > (int)(now.Part * 100))
            Set(new FlashState(FlashStage.Writing, part));
    }

    /// <summary>What esptool says about a board.</summary>
    public static (string Chip, int FlashMb, string DeviceId)? Report(string text)
    {
        var chip = ChipType().Match(text);
        var mac = Mac().Match(text);
        var flash = FlashSize().Match(text);
        if (!chip.Success || !mac.Success || !flash.Success) return null;
        // The firmware makes its id from the same address.
        return (chip.Groups[1].Value.ToLowerInvariant().Replace("-", "", StringComparison.Ordinal),
            int.Parse(flash.Groups[1].Value, CultureInfo.InvariantCulture),
            "dp-" + mac.Groups[1].Value.ToLowerInvariant().Replace(":", "", StringComparison.Ordinal));
    }

    private static FlashState Failed(FlashProblem problem) => new(FlashStage.Failed, Problem: problem);

    private void Set(FlashState state)
    {
        lock (_gate) _state = state;
        Changed?.Invoke();
    }

    [GeneratedRegex(@"(\d+\.\d)%")]
    private static partial Regex Percent();

    [GeneratedRegex(@"Chip type:\s+(ESP32[-A-Z0-9]*)")]
    private static partial Regex ChipType();

    [GeneratedRegex(@"MAC:\s+((?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2})\s")]
    private static partial Regex Mac();

    [GeneratedRegex(@"Detected flash size:\s+(\d+)MB")]
    private static partial Regex FlashSize();

    // ---- the program ----

    /// <summary>The app's own esptool; for a development build PlatformIO's. Null if neither is there.</summary>
    public static string? FindEsptool(string appFolder)
    {
        var home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        return new[]
        {
            Path.Combine(appFolder, "tools", "esptool.exe"),
            Path.Combine(home, ".platformio", "penv", "Scripts", "esptool.exe"),
        }.FirstOrDefault(System.IO.File.Exists);
    }

    /// <summary>Runs the program at <paramref name="path"/> as an <see cref="EsptoolRun"/>.</summary>
    public static EsptoolRun Program(string path) => async (arguments, onText, timeout) =>
    {
        var info = new ProcessStartInfo(path)
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true,
            RedirectStandardInput = true, StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
        };
        foreach (var argument in arguments) info.ArgumentList.Add(argument);
        info.Environment["TERM"] = "dumb"; // whole lines, no cursor movement
        info.Environment["PYTHONUNBUFFERED"] = "1";
        info.Environment["PYTHONUTF8"] = "1";
        try
        {
            using var process = Process.Start(info);
            if (process is null) return null;
            process.StandardInput.Close();
            var all = new StringBuilder();
            async Task Read(StreamReader from)
            {
                var buffer = new char[4096];
                int count;
                while ((count = await from.ReadAsync(buffer).ConfigureAwait(false)) > 0)
                {
                    var text = new string(buffer, 0, count);
                    lock (all)
                        if (all.Length < 1 << 20) all.Append(text);
                    onText?.Invoke(text);
                }
            }
            var reading = Task.WhenAll(Read(process.StandardOutput), Read(process.StandardError));
            using var limit = new CancellationTokenSource(timeout);
            try
            {
                await process.WaitForExitAsync(limit.Token).ConfigureAwait(false);
                await reading.WaitAsync(limit.Token).ConfigureAwait(false);
            }
            catch (OperationCanceledException)
            {
                process.Kill(entireProcessTree: true);
                return null;
            }
            lock (all) return (process.ExitCode, all.ToString());
        }
        catch (Exception ex) when (ex is Win32Exception or InvalidOperationException or IOException)
        {
            return null;
        }
    };
}
