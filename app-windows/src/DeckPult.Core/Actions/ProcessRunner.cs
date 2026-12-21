using System.ComponentModel;
using System.Diagnostics;

namespace DeckPult.Core.Actions;

/// <summary>Runs a program to its end, without ever waiting on it for longer than asked.</summary>
public static class ProcessRunner
{
    /// <summary>How long an approved command of a key may run before it is ended.</summary>
    public static readonly TimeSpan ActionTimeout = TimeSpan.FromSeconds(60);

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
    /// Returns the exit code. Output is not kept. After <paramref name="timeout"/> the program and everything it
    /// started are ended and <see cref="TimeoutException"/> is thrown.
    /// </summary>
    /// <exception cref="InvalidOperationException">The program cannot be started.</exception>
    public static async Task<int> RunAsync(ProcessStartInfo info, TimeSpan timeout, CancellationToken cancellationToken = default)
    {
        info.UseShellExecute = false;
        info.CreateNoWindow = true;
        // No pipes for the output: nothing can fill up and stop the program. An empty input ends anything that asks.
        info.RedirectStandardInput = true;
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
        return process.ExitCode;
    }
}
