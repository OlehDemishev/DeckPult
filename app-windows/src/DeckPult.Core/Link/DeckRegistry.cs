using DeckPult.Protocol;

namespace DeckPult.Core.Link;

/// <summary>A connected deck as the UI sees it.</summary>
public sealed record DeckSnapshot(
    string DeviceId,
    Hello Hello,
    LinkKind ActiveLink,
    IReadOnlyList<LinkKind> Links,
    bool VersionMismatch)
{
    public bool HasLink(LinkKind kind) => Links.Contains(kind);
}

/// <summary>A message from a deck, with the link it came on.</summary>
public sealed record DeckMessage(string DeviceId, LinkKind Link, Envelope Envelope);

/// <summary>
/// All decks with at least one established link. A deck with several links (USB, Bluetooth, Wi-Fi) is one entry;
/// sending uses the best live link and falls back to the next one when it is gone (LINK.md, "Session").
/// Thread-safe. Events are raised outside the lock, on whichever thread caused the change.
/// </summary>
public sealed class DeckRegistry
{
    private readonly object _gate = new();
    private readonly Dictionary<string, List<HostSession>> _links = new(StringComparer.Ordinal);
    private readonly ILinkLog _log;

    public DeckRegistry(ILinkLog log) => _log = log;

    /// <summary>The set of decks or their links changed.</summary>
    public event Action? Changed;

    /// <summary>A message for the app arrived from a deck (on any of its links).</summary>
    public event Action<DeckMessage>? MessageReceived;

    /// <summary>A deck (re)started its session; whatever it had staged (a half-sent layout) is gone.</summary>
    public event Action<string>? SessionStarted;

    /// <summary>
    /// Follows a session: it joins the registry once established and leaves when closed. Call before
    /// <see cref="HostSession.Start"/>.
    /// </summary>
    public void Track(HostSession session)
    {
        session.Established += OnEstablished;
        session.MessageReceived += OnMessage;
        session.Closed += OnClosed;
    }

    public IReadOnlyList<DeckSnapshot> Decks
    {
        get
        {
            lock (_gate)
            {
                return _links
                    .Where(entry => entry.Value.Count > 0)
                    .Select(entry => Snapshot(entry.Key, entry.Value))
                    .OrderBy(deck => deck.DeviceId, StringComparer.Ordinal)
                    .ToList();
            }
        }
    }

    public DeckSnapshot? Find(string deviceId)
    {
        lock (_gate)
            return _links.TryGetValue(deviceId, out var links) && links.Count > 0 ? Snapshot(deviceId, links) : null;
    }

    /// <summary>
    /// Sends on the best live link of the deck. A link that turns out closed or not ready before the message was
    /// written is skipped for the next one; a write that failed part-way is not repeated elsewhere (never twice).
    /// </summary>
    /// <param name="allowed">Links that may carry this message, e.g. <c>WifiConfig</c> only over USB or Bluetooth.</param>
    public async Task<SendResult> SendAsync(string deviceId, Envelope body, IReadOnlyCollection<LinkKind>? allowed = null,
        CancellationToken cancellationToken = default)
    {
        List<HostSession> candidates;
        lock (_gate)
        {
            if (!_links.TryGetValue(deviceId, out var links)) return SendResult.Closed;
            candidates = links.Where(s => allowed is null || allowed.Contains(s.Kind)).OrderBy(s => s.Kind).ToList();
        }
        var result = SendResult.Closed;
        foreach (var session in candidates)
        {
            result = await session.SendAsync(body, cancellationToken).ConfigureAwait(false);
            if (result is SendResult.Sent or SendResult.Failed) return result;
        }
        return result;
    }

    /// <summary>Closes the deck's links of one kind (e.g. Wi-Fi after its key was deleted).</summary>
    public void CloseLinks(string deviceId, LinkKind kind, CloseReason reason = CloseReason.Requested)
    {
        List<HostSession> toClose;
        lock (_gate)
        {
            if (!_links.TryGetValue(deviceId, out var links)) return;
            toClose = links.Where(s => s.Kind == kind).ToList();
        }
        foreach (var session in toClose) session.Close(reason);
    }

    private void OnEstablished(HostSession session)
    {
        var deviceId = session.DeviceId!;
        List<HostSession> replaced;
        lock (_gate)
        {
            if (!_links.TryGetValue(deviceId, out var links)) _links[deviceId] = links = [];
            // The newest link of a kind wins (LINK.md: an authenticated Wi-Fi link replaces the older one).
            replaced = links.Where(s => s != session && s.Kind == session.Kind).ToList();
            links.RemoveAll(replaced.Contains);
            if (!links.Contains(session)) links.Add(session);
        }
        foreach (var old in replaced) old.Close(CloseReason.Replaced);
        _log.Write(LogLevel.Info, $"deck {deviceId}: {session.Kind} link up");
        SafeRaise(() => SessionStarted?.Invoke(deviceId));
        SafeRaise(() => Changed?.Invoke());
    }

    private void OnMessage(HostSession session, Envelope envelope)
    {
        if (session.DeviceId is not { } deviceId) return;
        lock (_gate)
        {
            if (!_links.TryGetValue(deviceId, out var links) || !links.Contains(session)) return;
        }
        SafeRaise(() => MessageReceived?.Invoke(new DeckMessage(deviceId, session.Kind, envelope)));
    }

    private void OnClosed(HostSession session, CloseReason reason)
    {
        session.Established -= OnEstablished;
        session.MessageReceived -= OnMessage;
        session.Closed -= OnClosed;
        if (session.DeviceId is not { } deviceId) return;
        bool removed;
        lock (_gate)
        {
            removed = _links.TryGetValue(deviceId, out var links) && links.Remove(session);
            if (removed && links!.Count == 0) _links.Remove(deviceId);
        }
        if (!removed) return;
        _log.Write(LogLevel.Info, $"deck {deviceId}: {session.Kind} link down ({reason})");
        SafeRaise(() => Changed?.Invoke());
    }

    private static DeckSnapshot Snapshot(string deviceId, List<HostSession> links)
    {
        var best = links.OrderBy(s => s.Kind).First();
        return new DeckSnapshot(deviceId, best.Hello!, best.Kind, links.Select(s => s.Kind).Distinct().Order().ToList(),
            best.VersionMismatch);
    }

    private void SafeRaise(Action action)
    {
        try
        {
            action();
        }
        catch (Exception ex)
        {
            _log.Write(LogLevel.Error, $"registry event handler threw {ex.GetType().Name}");
        }
    }
}
