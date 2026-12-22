using System.ComponentModel;
using System.Diagnostics;
using System.Text;

namespace DeckPult.Core.Actions;

/// <summary>Runs a program to its end, without ever waiting on it for longer than asked.</summary>
public static class ProcessRunner
{
    /// <summary>How long an approved command of a key may run before it is ended.</summary>
    public static readonly TimeSpan ActionTimeout = TimeSpan.FromSeconds(60);

    /// <summary>How long a widget's command may take.</summary>
    public static readonly TimeSpan ReadTimeout = TimeSpan.FromSeconds(10);

    /// <summary>How much of a widget command's output is kept; the rest is read and dropped.</summary>
    public const int MaxOutputBytes = 64 * 1024;

    /// <summary>After a program ended, how long to go on reading: a child it left behind can keep the output open.</summary>
    private static readonly TimeSpan OutputGrace = TimeSpan.FromMilliseconds(500);

    /// <summary>
    /// What Windows runs for an approved command: <c>cmd.exe /d /s /c "command"</c>. With /s, cmd removes exactly the
    /// outer quotes and takes the rest as typed, so the command needs no escaping. /d skips AutoRun commands.
    /// </summary>
    public static ProcessStartInfo ForCmd(string command, string? workingDir, string cmdPath = "cmd.exe")
    {
        var info = new ProcessStartInfo(cmdPath) { Arguments = $"/d /s /c \"{command}\"" };
        if (!string.IsNullOrEmpty(workingDir)) info.WorkingDirectory = workingDir;
        return info;
    }

    /// <summary>
    /// The same for a command whose output is shown: cmd.exe and the programs that follow the console print in UTF-8, so
    /// letters outside the system's own code page arrive too. cmd.exe looks at the code page only when it starts, so a second
    /// one runs the command. It gets the command from a variable that the first one fills in after parsing its own line (/v:on,
    /// <c>!…!</c>); written into that line, <c>"a&amp;b"</c> would be cut at the <c>&amp;</c>. The console belongs to this one command.
    /// </summary>
    public static ProcessStartInfo ForCmdOutput(string command, string? workingDir, string cmdPath = "cmd.exe")
    {
        var info = ForCmd("", workingDir, cmdPath);
        info.Arguments = $"/d /v:on /s /c \"chcp 65001>nul & \"{cmdPath}\" /d /s /c \"!{CommandVariable}!\"\"";
        info.Environment[CommandVariable] = command;
        return info;
    }

    private const string CommandVariable = "DECKPULT_COMMAND";

    /// <summary>
    /// Returns the exit code. Output is not kept. After <paramref name="timeout"/> the program and everything it
    /// started are ended and <see cref="TimeoutException"/> is thrown.
    /// </summary>
    /// <exception cref="InvalidOperationException">The program cannot be started.</exception>
    public static async Task<int> RunAsync(ProcessStartInfo info, TimeSpan timeout, CancellationToken cancellationToken = default) =>
        (await RunCoreAsync(info, timeout, capture: false, cancellationToken).ConfigureAwait(false)).ExitCode;

    /// <summary>As <see cref="RunAsync"/>, with the first <see cref="MaxOutputBytes"/> bytes of what the program printed.</summary>
    public static Task<(int ExitCode, byte[] Output)> RunForOutputAsync(ProcessStartInfo info, TimeSpan timeout,
        CancellationToken cancellationToken = default) => RunCoreAsync(info, timeout, capture: true, cancellationToken);

    /// <summary>
    /// Text of a command: UTF-8 where it is valid UTF-8, else in <paramref name="consoleEncoding"/>: some programs print
    /// in the system's code page (850 in Germany, 866 in Ukraine) whatever the console says.
    /// </summary>
    public static string Decode(byte[] output, Encoding consoleEncoding)
    {
        // The cut at the size limit can fall inside a character.
        var length = output.Length;
        if (length == MaxOutputBytes)
        {
            var start = length - 1;
            while (start > length - 4 && (output[start] & 0xC0) == 0x80) start--;
            if (output[start] >= 0xC0) length = start;
        }
        try
        {
            return new UTF8Encoding(false, throwOnInvalidBytes: true).GetString(output, 0, length);
        }
        catch (DecoderFallbackException)
        {
            return consoleEncoding.GetString(output);
        }
    }

    private static async Task<(int ExitCode, byte[] Output)> RunCoreAsync(ProcessStartInfo info, TimeSpan timeout, bool capture,
        CancellationToken cancellationToken)
    {
        info.UseShellExecute = false;
        info.CreateNoWindow = true;
        // Without capture no pipe for the output: nothing can fill up and stop the program. An empty input ends anything that asks.
        info.RedirectStandardInput = true;
        info.RedirectStandardOutput = capture;
        using var process = new Process { StartInfo = info };
        try
        {
            if (!process.Start()) throw new InvalidOperationException("cannot start");
        }
        catch (Exception ex) when (ex is Win32Exception or DirectoryNotFoundException or FileNotFoundException)
        {
            throw new InvalidOperationException($"cannot start: {ex.Message}", ex);
        }
        try
        {
            process.StandardInput.Close();
        }
        catch (IOException)
        {
            // It ended already.
        }
        var output = new MemoryStream();
        var reading = capture ? Task.Run(() => ReadAll(process.StandardOutput.BaseStream, output), CancellationToken.None) : Task.CompletedTask;
        using var limit = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        limit.CancelAfter(timeout);
        try
        {
            await process.WaitForExitAsync(limit.Token).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            try
            {
                process.Kill(entireProcessTree: true);
            }
            catch (Exception ex) when (ex is InvalidOperationException or Win32Exception or NotSupportedException)
            {
                // Gone meanwhile, or not ours to end.
            }
            cancellationToken.ThrowIfCancellationRequested();
            throw new TimeoutException("timed out");
        }
        await Task.WhenAny(reading, Task.Delay(OutputGrace, CancellationToken.None)).ConfigureAwait(false);
        lock (output) return (process.ExitCode, output.ToArray());
    }

    private static void ReadAll(Stream from, MemoryStream to)
    {
        var buffer = new byte[16 * 1024];
        try
        {
            int count;
            while ((count = from.Read(buffer)) > 0)
            {
                lock (to) to.Write(buffer, 0, (int)Math.Min(count, MaxOutputBytes - to.Length));
            }
        }
        catch (Exception ex) when (ex is IOException or ObjectDisposedException or InvalidOperationException)
        {
            // The run is over and its pipe closed.
        }
    }
}
