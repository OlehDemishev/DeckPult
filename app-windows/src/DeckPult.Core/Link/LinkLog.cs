using System.Text;

namespace DeckPult.Core.Link;

public enum LogLevel { Debug, Info, Warning, Error }

/// <summary>
/// Diagnostic log of the link layer. Callers write lifecycle events only: never link keys, Wi-Fi passwords or
/// message contents (LINK.md, "Set-up"; CLAUDE.md, security).
/// </summary>
public interface ILinkLog
{
    void Write(LogLevel level, string message);
}

public sealed class NullLinkLog : ILinkLog
{
    public static readonly NullLinkLog Instance = new();
    public void Write(LogLevel level, string message) { }
}

/// <summary>Appends lines to a file, starting over once it passes <c>maxBytes</c> (the old file is kept as <c>.1</c>).</summary>
public sealed class FileLinkLog : ILinkLog
{
    private readonly string _path;
    private readonly long _maxBytes;
    private readonly TimeProvider _time;
    private readonly object _gate = new();

    public FileLinkLog(string path, TimeProvider time, long maxBytes = 1_000_000)
    {
        _path = path;
        _time = time;
        _maxBytes = maxBytes;
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
    }

    public LogLevel MinimumLevel { get; set; } = LogLevel.Info;

    public void Write(LogLevel level, string message)
    {
        if (level < MinimumLevel) return;
        var line = $"{_time.GetUtcNow():yyyy-MM-dd HH:mm:ss.fff}Z {level,-7} {message}{Environment.NewLine}";
        lock (_gate)
        {
            try
            {
                var info = new FileInfo(_path);
                if (info.Exists && info.Length > _maxBytes) File.Move(_path, _path + ".1", overwrite: true);
                File.AppendAllText(_path, line, Encoding.UTF8);
            }
            catch (IOException)
            {
                // Logging must never take the app down.
            }
            catch (UnauthorizedAccessException)
            {
            }
        }
    }
}
