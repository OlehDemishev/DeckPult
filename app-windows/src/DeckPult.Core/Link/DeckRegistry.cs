using DeckPult.Protocol;

namespace DeckPult.Core.Link;

/// <summary>A connected deck as the UI sees it.</summary>
public sealed record DeckSnapshot(
    string DeviceId,
    Hello Hello,
    LinkKind ActiveLink,
    IReadOnlyList<LinkKind> Links,
    bool VersionMismatch,
    LinkToken ActiveToken = default)
{
    public bool HasLink(LinkKind kind) => Links.Contains(kind);
}

/// <summary>A message from a deck, with the link it came on.</summary>
public sealed record DeckMessage(string DeviceId, LinkKind Link, Envelope Envelope, LinkToken Token = default);

/// <summary>The deck handled our messages on the link <paramref name="Token"/> up to seq <paramref name="Ack"/>.</summary>
public sealed record DeckAck(string DeviceId, LinkToken Token, uint Ack);

/// <summary>What the layout sync needs from the links: <see cref="DeckRegistry"/>, or a fake deck in tests.</summary>
public interface IDeckLinks
{
    event Action? Changed;
    event Action<DeckMessage>? MessageReceived;
    event Action<DeckAck>? AckReceived;
    event Action<string>? SessionStarted;
    IReadOnlyList<DeckSnapshot> Decks { get; }
    DeckSnapshot? Find(string deviceId);

    /// <summary>A page of the layout this computer last sent to the deck, or null.</summary>
    Page? SentPage(string deviceId, string pageId) => null;

    /// <summary>
    /// Sends on the best live link, or only on the link session <paramref name="only"/> if given (Closed if that one is
    /// gone), and tells which link and seq carried the message.
    /// </summary>
    Task<SentMessage> SendTrackedAsync(string deviceId, Envelope body, LinkToken? only = null,
        CancellationToken cancellationToken = default);
}

/// <summary>
/// All decks with at least one established link. A deck with several links (USB, Bluetooth, Wi-Fi) is one entry;
/// sending uses the best live link and falls back to the next one when it is gone (LINK.md, "Session").
/// Thread-safe. Events are raised outside the lock, on whichever thread caused the change.
/// </summary>
public sealed class DeckRegistry : IDeckLinks
{
    private readonly object _gate = new();
    private readonly Dictionary<string, List<HostSession>> _links = new(StringComparer.Ordinal);
    private readonly ILinkLog _log;

    public DeckRegistry(ILinkLog log) => _log = log;

    /// <summary>The live values each deck's tiles show from this computer.</summary>
    public TileMemory Tiles { get; } = new();

    public Page? SentPage(string deviceId, string pageId) => Tiles.SentPage(deviceId, pageId);

    /// <summary>The set of decks or their links changed.</summary>
    public event Action? Changed;

    /// <summary>A message for the app arrived from a deck (on any of its links).</summary>
    public event Action<DeckMessage>? MessageReceived;

    /// <summary>A deck (re)started its session; whatever it had staged (a half-sent layout) is gone.</summary>
    public event Action<string>? SessionStarted;

    /// <summary>A deck acknowledged our messages on one of its links (LINK.md rule 7).</summary>
    public event Action<DeckAck>? AckReceived;

    /// <summary>
    /// Follows a session: it joins the registry once established and leaves when closed. Call before
    /// <see cref="HostSession.Start"/>.
    /// </summary>
    public void Track(HostSession session)
    {
        session.Established += OnEstablished;
        session.MessageReceived += OnMessage;
        session.AckReceived += OnAck;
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
            if (result == SendResult.Sent) Tiles.Remember(deviceId, body);
            if (result is SendResult.Sent or SendResult.Failed) return result;
        }
        return result;
    }

    public async Task<SentMessage> SendTrackedAsync(string deviceId, Envelope body, LinkToken? only = null,
        CancellationToken cancellationToken = default)
    {
        List<HostSession> candidates;
        lock (_gate)
        {
            if (!_links.TryGetValue(deviceId, out var links)) return SentMessage.NotSent(SendResult.Closed);
            candidates = links.Where(s => only is null || s.Token == only).OrderBy(s => s.Kind).ToList();
        }
        var result = SentMessage.NotSent(SendResult.Closed);
        foreach (var session in candidates)
        {
            result = await session.SendTrackedAsync(body, cancellationToken).ConfigureAwait(false);
            if (result.Result == SendResult.Sent) Tiles.Remember(deviceId, body);
            if (result.Result is SendResult.Sent or SendResult.Failed) return result;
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
        var late = false;
        lock (_gate)
        {
            if (!_links.TryGetValue(deviceId, out var links)) _links[deviceId] = links = [];
            // The newest link of a kind wins (LINK.md: an authenticated Wi-Fi link replaces the older one).
            replaced = links.Where(s => s != session && s.Kind == session.Kind).ToList();
            // Two links can say Hello in the other order: then the older one, which came late, goes.
            if (replaced.Any(s => s.Id > session.Id)) late = true;
            else
            {
                links.RemoveAll(replaced.Contains);
                if (!links.Contains(session)) links.Add(session);
            }
        }
        if (late)
        {
            session.Close(CloseReason.Replaced);
            return;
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
        var token = session.Token;
        SafeRaise(() => MessageReceived?.Invoke(new DeckMessage(deviceId, session.Kind, envelope, token)));
    }

    private void OnAck(HostSession session, LinkToken token, uint ack)
    {
        if (session.DeviceId is not { } deviceId) return;
        lock (_gate)
        {
            if (!_links.TryGetValue(deviceId, out var links) || !links.Contains(session)) return;
        }
        SafeRaise(() => AckReceived?.Invoke(new DeckAck(deviceId, token, ack)));
    }

    private void OnClosed(HostSession session, CloseReason reason)
    {
        session.Established -= OnEstablished;
        session.MessageReceived -= OnMessage;
        session.AckReceived -= OnAck;
        session.Closed -= OnClosed;
        if (session.DeviceId is not { } deviceId) return;
        bool removed;
        lock (_gate)
        {
            removed = _links.TryGetValue(deviceId, out var links) && links.Remove(session);
            if (removed && links!.Count == 0) _links.Remove(deviceId);
        }
        if (!removed) return;
        if (Find(deviceId) is null) Tiles.Forget(deviceId);
        _log.Write(LogLevel.Info, $"deck {deviceId}: {session.Kind} link down ({reason})");
        SafeRaise(() => Changed?.Invoke());
    }

    private static DeckSnapshot Snapshot(string deviceId, List<HostSession> links)
    {
        var best = links.OrderBy(s => s.Kind).First();
        return new DeckSnapshot(deviceId, best.Hello!, best.Kind, links.Select(s => s.Kind).Distinct().Order().ToList(),
            best.VersionMismatch, best.Token);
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
