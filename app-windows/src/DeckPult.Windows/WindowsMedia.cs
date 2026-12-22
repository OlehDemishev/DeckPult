using System.Runtime.CompilerServices;
using DeckPult.Core.Actions;
using DeckPult.Core.Link;
using Windows.Media.Control;

namespace DeckPult.Windows;

/// <summary>
/// The programs Windows lists as players (Spotify, browsers, the Media Player, …), as its own volume picture shows them:
/// <c>GlobalSystemMediaTransportControlsSessionManager</c>, since Windows 10 1809. Reads only whether they play, never
/// what. Call off the UI thread.
/// </summary>
public sealed class WindowsMedia(ILinkLog log)
{
    private static readonly IReadOnlyDictionary<string, PlayerState> None = new Dictionary<string, PlayerState>();
    private static readonly TimeSpan RequestTimeout = TimeSpan.FromSeconds(5);
    private const long RetryAfterMs = 60_000;

    private readonly object _gate = new();
    private object? _manager; // no WinRT type in a field: the class must load where the projection does not
    private long _notBefore = long.MinValue;

    public IReadOnlyDictionary<string, PlayerState> Read()
    {
        lock (_gate)
        {
            if (Environment.TickCount64 < _notBefore) return None;
            try
            {
                return ReadCore();
            }
            catch (Exception ex)
            {
                // E.g. a Windows without media features, or the service behind it restarted.
                log.Write(LogLevel.Info, $"no players to follow ({ex.GetType().Name})");
                _manager = null;
                _notBefore = Environment.TickCount64 + RetryAfterMs;
                return None;
            }
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private Dictionary<string, PlayerState> ReadCore()
    {
        if (_manager is not GlobalSystemMediaTransportControlsSessionManager manager)
        {
            var request = GlobalSystemMediaTransportControlsSessionManager.RequestAsync().AsTask();
            if (!request.Wait(RequestTimeout)) throw new TimeoutException();
            _manager = manager = request.Result;
        }
        var players = new Dictionary<string, PlayerState>(StringComparer.Ordinal);
        foreach (var session in manager.GetSessions())
        {
            var state = session.GetPlaybackInfo()?.PlaybackStatus switch
            {
                GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing => PlayerState.Playing,
                // Between two tracks.
                GlobalSystemMediaTransportControlsSessionPlaybackStatus.Changing => PlayerState.Playing,
                GlobalSystemMediaTransportControlsSessionPlaybackStatus.Paused => PlayerState.Paused,
                _ => PlayerState.Other,
            };
            // A browser can have several; the one that plays counts.
            var id = session.SourceAppUserModelId ?? "";
            if (!players.TryGetValue(id, out var known) || known != PlayerState.Playing) players[id] = state;
        }
        return players;
    }
}
