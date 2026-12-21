using System.Diagnostics;
using System.Text;
using DeckPult.Core.Link;
using static DeckPult.Windows.NativeMethods;

namespace DeckPult.Windows;

/// <summary>
/// Tells which application's window is in front, for the per-application pages. Windows delivers the notifications to
/// the thread that asked for them, through its message loop: create and dispose this on the UI thread.
/// </summary>
public sealed class ForegroundAppWatcher : IDisposable
{
    private readonly ILinkLog _log;
    private readonly Action<string, string?> _changed;
    private readonly WinEventProc _callback; // kept, so the delegate outlives the hook
    private IntPtr _hook;
    private string _last = "";

    /// <param name="changed">Program name without ".exe", and its display name if it has one. Called on the UI thread.</param>
    public ForegroundAppWatcher(ILinkLog log, Action<string, string?> changed)
    {
        _log = log;
        _changed = changed;
        _callback = OnEvent;
        _hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, IntPtr.Zero, _callback, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (_hook == IntPtr.Zero) _log.Write(LogLevel.Warning, "cannot watch the foreground window; pages do not follow applications");
    }

    private void OnEvent(IntPtr hook, uint eventId, IntPtr window, int objectId, int childId, uint thread, uint time)
    {
        try
        {
            if (window == IntPtr.Zero || GetWindowThreadProcessId(window, out var processId) == 0 || processId == 0) return;
            var path = ImagePath(processId);
            if (path is null || path == _last) return;
            _last = path;
            string? display = null;
            try
            {
                display = FileVersionInfo.GetVersionInfo(path).FileDescription;
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                // A name is enough.
            }
            _changed(Path.GetFileNameWithoutExtension(path), string.IsNullOrWhiteSpace(display) ? null : display.Trim());
        }
        catch (Exception ex)
        {
            // Never let an exception cross into Windows' callback.
            _log.Write(LogLevel.Warning, $"foreground window not read ({ex.GetType().Name})");
        }
    }

    private static string? ImagePath(uint processId)
    {
        var process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, processId);
        if (process == IntPtr.Zero) return null; // e.g. a window of an elevated program
        try
        {
            var text = new StringBuilder(1024);
            var size = text.Capacity;
            return QueryFullProcessImageName(process, 0, text, ref size) ? text.ToString(0, size) : null;
        }
        finally
        {
            CloseProcessHandle(process);
        }
    }

    public void Dispose()
    {
        if (_hook == IntPtr.Zero) return;
        UnhookWinEvent(_hook);
        _hook = IntPtr.Zero;
    }
}
