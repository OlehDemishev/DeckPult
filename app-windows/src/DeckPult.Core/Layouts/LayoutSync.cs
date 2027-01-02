using System.Collections.Immutable;
using System.Text;
using System.Text.Json.Nodes;
using System.Threading.Channels;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;
using DeckPult.Protocol;

namespace DeckPult.Core.Layouts;

/// <summary>
/// Keeps each deck's layout document and the deck in step (docs/EDITOR.md, "Keeping computer and deck in step"):
/// decides on every <c>LayoutState</c> and after every user action, sends (each message confirmed with <c>Ping</c>,
/// LINK.md rule 7), uploads missing icons, reads layouts and icons back, reports progress.
/// </summary>
/// <remarks>
/// Everything happens on one internal loop, so there are no locks: link events and requests are queued and handled in
/// order. Writes to the links run off the loop and report back to it. A transfer is bound to the link session it started
/// on; when the deck's best link changes, it fails and starts again on the next <c>LayoutState</c>.
/// Events are raised on the loop: keep handlers short.
/// Logs carry ids, revisions and counts only, never layout content (text actions may hold secrets).
/// </remarks>
public sealed class LayoutSync : IAsyncDisposable
{
    /// <summary>docs/EDITOR.md, "Pull" (and LINK.md rule 3 for confirmations): no answer this long fails the step.</summary>
    public static readonly TimeSpan AnswerTimeout = TimeSpan.FromSeconds(15);

    public const int MaxNameCharacters = 40;

    private readonly IDeckLinks _links;
    private readonly LayoutStore _store;
    private readonly ILinkKeyStore? _keys;
    private readonly TimeProvider _time;
    private readonly ILinkLog _log;
    private readonly Channel<Action> _work = Channel.CreateUnbounded<Action>(new UnboundedChannelOptions { SingleReader = true });
    private readonly Dictionary<string, Deck> _decks = new(StringComparer.Ordinal);
    private readonly Dictionary<LinkToken, uint> _acks = [];
    private ImmutableDictionary<string, string> _names = ImmutableDictionary<string, string>.Empty;
    private Task? _loop;
    private long _nextTransferId;
    private int _started;

    public LayoutSync(IDeckLinks links, LayoutStore store, ILinkKeyStore? keys, TimeProvider time, ILinkLog log)
    {
        _links = links;
        _store = store;
        _keys = keys;
        _time = time;
        _log = log;
    }

    /// <summary>A deck became known or connected, was renamed or forgotten, or its link changed.</summary>
    public event Action? DevicesChanged;

    /// <summary>A deck's <see cref="SyncInfo"/> changed.</summary>
    public event Action<string, SyncInfo>? SyncChanged;

    /// <summary>A pull replaced a deck's document.</summary>
    public event Action<string, LayoutDocument>? LayoutChanged;

    /// <summary>Loads the store, deletes icons no document uses, then follows the links.</summary>
    public void Start()
    {
        if (Interlocked.Exchange(ref _started, 1) != 0) return;
        foreach (var record in _store.LoadDecks()) _decks[record.DeviceId] = new Deck(record);
        var used = _decks.Values.SelectMany(d => d.Record.Layout?.UploadedIcons() ?? []).ToHashSet(StringComparer.Ordinal);
        var deleted = _store.DeleteIconsExcept(used);
        _log.Write(LogLevel.Info, $"layouts: {_decks.Count} decks known, {deleted} unused icons deleted");
        UpdateNames();
        _links.Changed += OnLinksChanged;
        _links.MessageReceived += OnMessage;
        _links.AckReceived += OnAck;
        _loop = Task.Run(RunAsync);
        Post(LinksChanged);
    }

    public async ValueTask DisposeAsync()
    {
        _links.Changed -= OnLinksChanged;
        _links.MessageReceived -= OnMessage;
        _links.AckReceived -= OnAck;
        _work.Writer.TryComplete();
        if (_loop is not null) await _loop.ConfigureAwait(false);
        foreach (var deck in _decks.Values) deck.Transfer?.Timer?.Dispose();
    }

    /// <summary>The name shown for a deck (the user's, or the default one). Safe from any thread.</summary>
    /// <summary>The i18n string <c>shell.deck.default_name</c>; set before <see cref="Start"/>.</summary>
    public string DefaultNameFormat { get; init; } = DeckNames.DefaultFormat;

    /// <summary>Whether a deck with this id has been used with this computer.</summary>
    public bool Knows(string deviceId) => _names.ContainsKey(deviceId);

    public string NameOf(string deviceId) => _names.TryGetValue(deviceId, out var name) ? name : deviceId;

    // ---- requests (from the bridge) ----

    public Task<IReadOnlyList<DeviceInfo>> ListDevicesAsync() => Call(ListDevices);

    public Task RenameAsync(string deviceId, string name) => Call(() =>
    {
        var deck = Get(deviceId);
        var trimmed = name.Trim();
        if (trimmed.EnumerateRunes().Count() > MaxNameCharacters || trimmed.Any(char.IsControl))
            throw new BridgeException(BridgeError.BadRequest, "name too long or with control characters");
        var previous = deck.Record.Name;
        deck.Record.Name = trimmed.Length == 0 ? null : trimmed;
        Persist(deck, () => deck.Record.Name = previous);
        UpdateNames();
        RaiseDevicesChanged();
        return true;
    });

    public Task ForgetAsync(string deviceId) => Call(() =>
    {
        var deck = Get(deviceId);
        if (deck.Snapshot is not null) throw new BridgeException(BridgeError.Busy, "deck is connected");
        try
        {
            _store.DeleteDeck(deviceId);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            throw new BridgeException(BridgeError.Storage, ex.GetType().Name);
        }
        _keys?.Delete(deviceId); // LINK.md: removing a deck deletes its Wi-Fi key
        _decks.Remove(deviceId);
        _log.Write(LogLevel.Info, $"layouts: {deviceId} forgotten");
        UpdateNames();
        RaiseDevicesChanged();
        return true;
    });

    public Task<(LayoutDocument? Layout, SyncInfo Sync)> GetLayoutAsync(string deviceId) => Call(() =>
    {
        var deck = Get(deviceId);
        return (deck.Record.Layout, ComputeSync(deck));
    });

    /// <summary>Stores a document from the editor; does not send it.</summary>
    public Task<LayoutDocument> SaveLayoutAsync(string deviceId, JsonNode? layout) => Call(() =>
    {
        var deck = Get(deviceId);
        LayoutDocument doc;
        try
        {
            doc = LayoutDocument.FromJson(layout);
        }
        catch (LayoutException ex)
        {
            throw new BridgeException(BridgeError.InvalidLayout, ex.Message);
        }
        var existing = deck.Record.Layout;
        if (existing is not null)
        {
            // The app owns id and revision; a save naming another layout comes from an editor that missed a pull.
            if (doc.LayoutId is not ("" or LayoutDocument.DefaultLayoutId) && doc.LayoutId != existing.LayoutId)
                throw new BridgeException(BridgeError.InvalidLayout, "layoutId is not the stored one");
            doc = doc.With(existing.LayoutId, existing.Revision);
        }
        else
        {
            var id = Guid.TryParseExact(doc.LayoutId, "D", out _) ? doc.LayoutId.ToLowerInvariant() : NewLayoutId();
            doc = doc.With(id, 0);
        }
        if (LayoutRules.Problem(doc) is { } problem) throw new BridgeException(BridgeError.InvalidLayout, problem);
        var changed = existing is null || existing.ContentKey != doc.ContentKey;
        var (oldLayout, oldEdited) = (deck.Record.Layout, deck.Record.Edited);
        deck.Record.Layout = doc;
        if (changed) deck.Record.Edited = true;
        Persist(deck, () => (deck.Record.Layout, deck.Record.Edited) = (oldLayout, oldEdited));
        if (changed && deck.Transfer is { Kind: TransferKind.Pull } pull) pull.SavedDuring = true;
        Evaluate(deck, user: false, mayStart: false);
        Report(deck);
        return doc;
    });

    /// <summary>The user pressed "Send to deck": sent now, or on the next connection.</summary>
    public Task SendLayoutAsync(string deviceId) => Call(() =>
    {
        var deck = Get(deviceId);
        if (deck.Record.Layout is null) throw new BridgeException(BridgeError.NotFound, "no layout to send");
        if (deck.Conflict) throw new BridgeException(BridgeError.Busy, "conflict: resolve it first");
        if (!deck.Record.SendRequested)
        {
            deck.Record.SendRequested = true;
            Persist(deck, () => deck.Record.SendRequested = false);
        }
        if (deck.Transfer is { Kind: TransferKind.Send } running) running.AskedAgain = true;
        deck.Failure = null;
        deck.FailedOn = null;
        Evaluate(deck, user: true);
        Report(deck);
        return true;
    });

    /// <summary>
    /// Keeps this computer's document (send) or the deck's (pull): ends a conflict, and works the same without one. Not
    /// connected: done on the next connection. <c>busy</c> while a send or pull runs.
    /// </summary>
    public Task ResolveAsync(string deviceId, bool keepComputer) => Call(() =>
    {
        var deck = Get(deviceId);
        if (deck.Transfer is { Kind: TransferKind.Send or TransferKind.Pull }) throw new BridgeException(BridgeError.Busy, "a transfer is running");
        if (keepComputer && deck.Record.Layout is null) throw new BridgeException(BridgeError.NotFound, "no layout to send");
        deck.Conflict = false;
        deck.Failure = null;
        deck.FailedOn = null;
        deck.Resolution = keepComputer ? Resolution.Computer : Resolution.Deck;
        if (keepComputer && !deck.Record.SendRequested)
        {
            deck.Record.SendRequested = true;
            Persist(deck, () => deck.Record.SendRequested = false);
        }
        Evaluate(deck, user: true);
        Report(deck);
        return true;
    });

    /// <summary>Stores an icon file and returns its id.</summary>
    public Task<string> PutIconAsync(byte[] file) => Call(() =>
    {
        try
        {
            return _store.PutIcon(file);
        }
        catch (ArgumentException ex)
        {
            throw new BridgeException(BridgeError.InvalidIcon, ex.Message);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            throw new BridgeException(BridgeError.Storage, ex.GetType().Name);
        }
    });

    public Task<byte[]> GetIconAsync(string iconId) => Call(() =>
    {
        try
        {
            return _store.ReadIcon(iconId) ?? throw new BridgeException(BridgeError.NotFound);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            throw new BridgeException(BridgeError.Storage, ex.GetType().Name);
        }
    });

    /// <summary>Completes once everything queued so far has been handled (tests).</summary>
    internal Task FlushAsync() => Call(() => true);

    /// <summary>
    /// Completes once the loop has nothing left to do (tests with links that answer synchronously; time only moves when
    /// the test moves it). Work queued by the item running when the marker was posted lands behind the marker, so the
    /// marker is posted again until it finds nothing queued behind it.
    /// </summary>
    internal async Task SettleAsync()
    {
        while (!await Call(() => !_work.Reader.TryPeek(out _)).ConfigureAwait(false))
        {
        }
    }

    // ---- loop ----

    private async Task RunAsync()
    {
        await foreach (var work in _work.Reader.ReadAllAsync().ConfigureAwait(false))
        {
            try
            {
                work();
            }
            catch (Exception ex)
            {
                _log.Write(LogLevel.Error, $"layouts: {ex.GetType().Name} in the sync loop");
            }
        }
    }

    private void Post(Action work)
    {
        if (!_work.Writer.TryWrite(work)) _log.Write(LogLevel.Debug, "layouts: work after shutdown dropped");
    }

    private Task<T> Call<T>(Func<T> function)
    {
        var reply = new TaskCompletionSource<T>(TaskCreationOptions.RunContinuationsAsynchronously);
        var work = () =>
        {
            try
            {
                reply.TrySetResult(function());
            }
            catch (Exception ex)
            {
                reply.TrySetException(ex);
            }
        };
        if (Volatile.Read(ref _started) == 0 || !_work.Writer.TryWrite(work))
            reply.TrySetException(new BridgeException(BridgeError.Storage, "layout sync is not running"));
        return reply.Task;
    }

    private Deck Get(string deviceId)
    {
        if (!SessionCore.IsWellFormedDeviceId(deviceId)) throw new BridgeException(BridgeError.BadRequest, "malformed deviceId");
        return _decks.TryGetValue(deviceId, out var deck) ? deck : throw new BridgeException(BridgeError.NotFound, "unknown deck");
    }

    // ---- link events (any thread) ----

    private void OnLinksChanged() => Post(LinksChanged);
    private void OnMessage(DeckMessage message) => Post(() => Message(message));
    private void OnAck(DeckAck ack) => Post(() => Ack(ack));

    private void LinksChanged()
    {
        var snapshots = _links.Decks.ToDictionary(d => d.DeviceId, StringComparer.Ordinal);
        var devicesChanged = false;
        foreach (var (deviceId, snapshot) in snapshots)
        {
            if (!_decks.TryGetValue(deviceId, out var deck))
            {
                _decks[deviceId] = deck = new Deck(new DeckRecord(deviceId));
                devicesChanged = true;
            }
            if (!snapshot.Hello.Equals(deck.Record.Hello))
            {
                var previous = deck.Record.Hello;
                deck.Record.Hello = snapshot.Hello.Clone();
                TryPersist(deck);
                devicesChanged |= previous is null || previous.BoardId != snapshot.Hello.BoardId
                                  || previous.FirmwareVersion != snapshot.Hello.FirmwareVersion
                                  || previous.ProtocolVersion != snapshot.Hello.ProtocolVersion;
            }
            if (deck.Snapshot is null || deck.Snapshot.ActiveToken != snapshot.ActiveToken
                || deck.Snapshot.ActiveLink != snapshot.ActiveLink || deck.Snapshot.VersionMismatch != snapshot.VersionMismatch)
                devicesChanged = true;
            deck.Snapshot = snapshot;
        }
        foreach (var deck in _decks.Values)
        {
            if (!snapshots.ContainsKey(deck.Record.DeviceId) && deck.Snapshot is not null)
            {
                deck.Snapshot = null;
                deck.State = null;
                deck.Conflict = false;
                deck.IconError = null;
                devicesChanged = true;
            }
            // LINK.md: messages are never sent twice. A transfer whose link is no longer the best one fails; it starts
            // again on the next LayoutState.
            if (deck.Transfer is { } transfer && transfer.Token != deck.Snapshot?.ActiveToken)
                LinkLost(deck, transfer);
            Evaluate(deck, user: false);
            Report(deck);
        }
        var live = snapshots.Values.Select(s => s.ActiveToken).ToHashSet();
        foreach (var token in _acks.Keys.Where(t => !live.Contains(t)).ToList()) _acks.Remove(token);
        if (devicesChanged)
        {
            UpdateNames();
            RaiseDevicesChanged();
        }
    }

    private void Message(DeckMessage message)
    {
        if (!_decks.TryGetValue(message.DeviceId, out var deck)) return;
        var envelope = message.Envelope;
        switch (envelope.BodyCase)
        {
            case Envelope.BodyOneofCase.LayoutState:
                LayoutStateArrived(deck, message.Token, envelope.LayoutState);
                break;
            case Envelope.BodyOneofCase.Error:
                if (deck.Transfer is { } transfer && transfer.Token == message.Token)
                {
                    transfer.Errors.Add(envelope.Error);
                    if (transfer.Errors.Count > 32) transfer.Errors.RemoveAt(0);
                    Progress(deck, transfer);
                }
                break;
            case Envelope.BodyOneofCase.LayoutPage:
            case Envelope.BodyOneofCase.IconChunk:
                if (deck.Transfer is { Kind: TransferKind.Pull } pull && pull.Token == message.Token && pull.Expects(envelope))
                {
                    pull.Answer = envelope;
                    Progress(deck, pull);
                }
                break;
        }
    }

    private void Ack(DeckAck ack)
    {
        if (!_acks.TryGetValue(ack.Token, out var known) || ack.Ack > known) _acks[ack.Token] = ack.Ack;
        if (_decks.TryGetValue(ack.DeviceId, out var deck) && deck.Transfer is { } transfer && transfer.Token == ack.Token)
            Progress(deck, transfer);
    }

    private uint AckOf(LinkToken token) => _acks.GetValueOrDefault(token);

    private void LayoutStateArrived(Deck deck, LinkToken token, LayoutState state)
    {
        deck.State = state;
        deck.StateToken = token;
        if (deck.Transfer is { } transfer)
        {
            if (transfer.Kind == TransferKind.Send && transfer.Token == token
                && state.LayoutId == transfer.Document!.LayoutId && state.Revision == transfer.Revision)
            {
                SendSucceeded(deck, transfer);
            }
            // Otherwise the transfer goes on; this state is used when it ends.
            return;
        }
        Evaluate(deck, user: false);
        Report(deck);
    }

    // ---- deciding ----

    private enum Decision { Nothing, Send, Pull, Conflict }

    /// <summary>The table of docs/EDITOR.md, "Keeping computer and deck in step".</summary>
    private static Decision Decide(LayoutState state, DeckRecord record)
    {
        var doc = record.Layout;
        if (doc is null) return state.PageCount > 0 ? Decision.Pull : Decision.Nothing;
        var sentBefore = record.SyncedRevision > 0;
        var changedHere = record.Edited || record.SendRequested; // EDITOR.md: sendRequested counts as edited
        if (state.LayoutId is "" or LayoutDocument.DefaultLayoutId)
            return sentBefore || record.SendRequested ? Decision.Send : Decision.Nothing;
        if (state.LayoutId == doc.LayoutId)
        {
            if (state.Revision == record.SyncedRevision) return record.SendRequested ? Decision.Send : Decision.Nothing;
            return changedHere ? Decision.Conflict : Decision.Pull;
        }
        return !sentBefore && !changedHere ? Decision.Pull : Decision.Conflict;
    }

    /// <summary>The deck is connected on its best link, speaks our protocol, and told its state on that link.</summary>
    private static bool IsActionable(Deck deck) =>
        deck.Snapshot is { VersionMismatch: false } snapshot && deck.State is not null && deck.StateToken == snapshot.ActiveToken;

    /// <param name="user">A user action: tries again even on the link where the last attempt failed.</param>
    /// <param name="mayStart">False for <c>layout.save</c>: it updates the conflict flag but never starts (or retries)
    /// a send or pull.</param>
    private void Evaluate(Deck deck, bool user, bool mayStart = true)
    {
        if (deck.Transfer is not null || !IsActionable(deck)) return;
        var decision = deck.Resolution switch
        {
            // The user's choice in a conflict (or without one): keep this computer's document or the deck's.
            Resolution.Computer when deck.Record.Layout is not null => Decision.Send,
            Resolution.Deck => deck.State!.PageCount > 0 ? Decision.Pull : Decision.Nothing,
            _ => Decide(deck.State!, deck.Record),
        };
        if (decision == Decision.Nothing) deck.Resolution = Resolution.None;
        deck.Conflict = decision == Decision.Conflict;
        switch (decision)
        {
            case Decision.Conflict:
                _log.Write(LogLevel.Info, $"layouts: {deck.Record.DeviceId} conflict (deck {deck.State!.LayoutId} r{deck.State.Revision})");
                return;
            case Decision.Nothing:
                deck.Failure = null;
                deck.FailedOn = null;
                UploadMissingIcon(deck);
                return;
        }
        if (!mayStart) return;
        // Not in a loop: after a failure, the next attempt waits for another link (a reconnect) or the user.
        if (!user && deck.FailedOn == deck.StateToken) return;
        deck.Resolution = Resolution.None;
        if (decision == Decision.Send) StartSend(deck);
        else StartPull(deck);
    }

    // ---- transfers ----

    private enum TransferKind { Send, Pull, Icon }

    private enum Resolution { None, Computer, Deck }

    private Transfer NewTransfer(Deck deck, TransferKind kind)
    {
        var transfer = new Transfer(kind, deck.Snapshot!.ActiveToken, ++_nextTransferId);
        deck.Transfer = transfer;
        return transfer;
    }

    /// <summary>Sends one message on the transfer's link, followed by a Ping if it must be confirmed (rule 7).</summary>
    private void Issue(Deck deck, Transfer transfer, Envelope body, bool confirm)
    {
        var step = ++transfer.Step;
        transfer.InFlight = true;
        transfer.AwaitSeq = 0;
        transfer.Timer?.Dispose();
        transfer.Timer = null;
        _ = SendOffLoopAsync(deck.Record.DeviceId, transfer, step, body, confirm);
    }

    private async Task SendOffLoopAsync(string deviceId, Transfer transfer, int step, Envelope body, bool confirm)
    {
        SentMessage sent;
        try
        {
            sent = await _links.SendTrackedAsync(deviceId, body, transfer.Token).ConfigureAwait(false);
            if (sent.Result == SendResult.Sent && confirm)
            {
                var ping = new Envelope { Ping = new Ping { TimestampMs = (ulong)Math.Max(0, _time.GetUtcNow().ToUnixTimeMilliseconds()) } };
                var confirmation = await _links.SendTrackedAsync(deviceId, ping, transfer.Token).ConfigureAwait(false);
                if (confirmation.Result != SendResult.Sent) sent = sent with { Result = confirmation.Result };
            }
        }
        catch (Exception ex) when (ex is not OutOfMemoryException)
        {
            _log.Write(LogLevel.Debug, $"layouts: send threw {ex.GetType().Name}");
            sent = SentMessage.NotSent(SendResult.Failed);
        }
        Post(() => Sent(deviceId, transfer, step, sent));
    }

    private void Sent(string deviceId, Transfer transfer, int step, SentMessage sent)
    {
        if (!_decks.TryGetValue(deviceId, out var deck) || deck.Transfer != transfer || transfer.Step != step) return;
        transfer.InFlight = false;
        if (sent.Result != SendResult.Sent || sent.Token != transfer.Token)
        {
            LinkLost(deck, transfer);
            return;
        }
        transfer.AwaitSeq = sent.Seq;
        transfer.Seqs.Add(sent.Seq);
        // The answer must come within 15 s of the write (LINK.md rule 3, EDITOR.md "Pull").
        transfer.Timer = _time.CreateTimer(_ => Post(() => TimedOut(deviceId, transfer, step)), null, AnswerTimeout, Timeout.InfiniteTimeSpan);
        Progress(deck, transfer);
    }

    private void TimedOut(string deviceId, Transfer transfer, int step)
    {
        if (!_decks.TryGetValue(deviceId, out var deck) || deck.Transfer != transfer || transfer.Step != step) return;
        _log.Write(LogLevel.Info, $"layouts: {deviceId} {transfer.Kind} got no answer in time");
        switch (transfer.Kind)
        {
            case TransferKind.Icon:
                deck.IconFailures(transfer.Token).Add(transfer.IconId!);
                EndTransfer(deck);
                Evaluate(deck, user: false);
                break;
            case TransferKind.Pull when transfer.PullIcons is not null:
                // The document is stored; icons may follow another time.
                FinishPull(deck);
                break;
            default:
                Fail(deck, SyncError.Timeout);
                break;
        }
        Report(deck);
    }

    /// <summary>Looks whether the current step is answered: an Error for one of ours, an ack, an awaited message.</summary>
    private void Progress(Deck deck, Transfer transfer)
    {
        if (deck.Transfer != transfer || transfer.InFlight) return;
        if (transfer.Errors.FirstOrDefault(e => transfer.Seqs.Contains(e.InReplyTo)) is { } error)
        {
            transfer.Errors.Remove(error);
            Refused(deck, transfer, error);
            return;
        }
        switch (transfer.Kind)
        {
            case TransferKind.Send:
                if (transfer.AwaitSeq == 0 || AckOf(transfer.Token) < transfer.AwaitSeq) return;
                if (transfer.Step >= transfer.Document!.Pages.Count + 2)
                {
                    // The commit was handled without the LayoutState that must come before its Pong.
                    _log.Write(LogLevel.Warning, $"layouts: {deck.Record.DeviceId} commit confirmed without LayoutState");
                    Fail(deck, SyncError.Rejected);
                    Report(deck);
                    return;
                }
                SendNext(deck, transfer);
                break;
            case TransferKind.Icon:
                if (transfer.AwaitSeq == 0 || AckOf(transfer.Token) < transfer.AwaitSeq) return;
                transfer.Offset += Math.Min(IconFile.ChunkBytes, transfer.IconData!.Length - transfer.Offset);
                if (transfer.Offset >= transfer.IconData.Length)
                {
                    // The deck sent LayoutState (stored) before the Pong; continue from it. If that state still lists
                    // the icon as missing, the deck did not keep it: not again on this link (no upload loop).
                    if (deck.State?.MissingIcons.Contains(transfer.IconId!) == true)
                    {
                        _log.Write(LogLevel.Warning, $"layouts: {deck.Record.DeviceId} icon {transfer.IconId} still missing after its upload");
                        deck.IconFailures(transfer.Token).Add(transfer.IconId!);
                    }
                    else
                    {
                        _log.Write(LogLevel.Info, $"layouts: {deck.Record.DeviceId} icon {transfer.IconId} uploaded");
                    }
                    EndTransfer(deck);
                    Evaluate(deck, user: false);
                    Report(deck);
                    return;
                }
                SendIconChunk(deck, transfer);
                break;
            case TransferKind.Pull:
                if (transfer.Answer is not { } answer) return;
                transfer.Answer = null;
                PullAnswered(deck, transfer, answer);
                break;
        }
        Report(deck);
    }

    private void Refused(Deck deck, Transfer transfer, Error error)
    {
        _log.Write(LogLevel.Info, $"layouts: {deck.Record.DeviceId} {transfer.Kind} refused ({error.Code})");
        switch (transfer.Kind)
        {
            case TransferKind.Send:
                Fail(deck, error.Code == ErrorCode.StorageFull ? SyncError.StorageFull : SyncError.Rejected);
                break;
            case TransferKind.Icon:
                // Not retried on this link.
                deck.IconFailures(transfer.Token).Add(transfer.IconId!);
                if (error.Code == ErrorCode.StorageFull) deck.IconError = SyncError.StorageFull;
                EndTransfer(deck);
                Evaluate(deck, user: false);
                break;
            case TransferKind.Pull when transfer.PullIcons is not null:
                // The deck does not have this icon (any more); go on with the next.
                transfer.PullIcons.Dequeue();
                transfer.IconBuffer.Clear();
                PullNextIcon(deck, transfer);
                break;
            case TransferKind.Pull when error.Code == ErrorCode.BadLayout:
                // The layout changed meanwhile: start again from the next LayoutState (or the newer one already here).
                var newer = deck.State is { } latest && !latest.Equals(transfer.PullBase);
                EndTransfer(deck);
                if (newer) Evaluate(deck, user: false);
                break;
            default:
                Fail(deck, SyncError.Rejected);
                break;
        }
        Report(deck);
    }

    private void LinkLost(Deck deck, Transfer transfer)
    {
        _log.Write(LogLevel.Info, $"layouts: {deck.Record.DeviceId} {transfer.Kind} ended: link changed or lost");
        switch (transfer.Kind)
        {
            case TransferKind.Icon:
                EndTransfer(deck); // finishes by itself after the reconnect
                break;
            case TransferKind.Pull when transfer.PullIcons is not null:
                FinishPull(deck);
                break;
            default:
                Fail(deck, SyncError.Link);
                break;
        }
        Report(deck);
    }

    private void EndTransfer(Deck deck)
    {
        deck.Transfer?.Timer?.Dispose();
        deck.Transfer = null;
    }

    private void Fail(Deck deck, SyncError error)
    {
        var transfer = deck.Transfer;
        EndTransfer(deck);
        deck.Failure = error;
        deck.FailedOn = transfer?.Token;
    }

    // send

    private void StartSend(Deck deck)
    {
        var doc = deck.Record.Layout!;
        var transfer = NewTransfer(deck, TransferKind.Send);
        transfer.Document = doc;
        transfer.Revision = Math.Max(doc.Revision, deck.State?.Revision ?? 0) + 1;
        _log.Write(LogLevel.Info, $"layouts: {deck.Record.DeviceId} sending {doc.LayoutId} r{transfer.Revision}, {doc.Pages.Count} pages");
        transfer.Step = 0;
        SendNext(deck, transfer);
    }

    /// <summary>Begin, every page, commit (step 1, 2 .. n + 1, n + 2).</summary>
    private void SendNext(Deck deck, Transfer transfer)
    {
        var doc = transfer.Document!;
        var next = transfer.Step; // index of the message to send now: 0 = begin
        Envelope body;
        if (next == 0)
            body = new Envelope
            {
                LayoutBegin = new LayoutBegin
                {
                    LayoutId = doc.LayoutId, Revision = transfer.Revision, PageCount = (uint)doc.Pages.Count, StartPageId = doc.StartPageId,
                    Rotation = doc.Rotation, Wallpaper = doc.Wallpaper, Transition = doc.Transition,
                },
            };
        else if (next <= doc.Pages.Count)
            body = new Envelope { LayoutPage = new LayoutPage { Revision = transfer.Revision, Index = (uint)(next - 1), Page = doc.Pages[next - 1] } };
        else
            body = new Envelope { LayoutCommit = new LayoutCommit { Revision = transfer.Revision } };
        Issue(deck, transfer, body, confirm: true);
    }

    private void SendSucceeded(Deck deck, Transfer transfer)
    {
        var record = deck.Record;
        var sent = transfer.Document!;
        var current = record.Layout ?? sent;
        var before = (record.Layout, record.SyncedRevision, record.Edited, record.SendRequested);
        record.Layout = current.With(sent.LayoutId, transfer.Revision);
        record.SyncedRevision = transfer.Revision;
        // Edits saved during the send stay edited (and a send asked for meanwhile stays asked for).
        record.Edited = current.ContentKey != sent.ContentKey;
        record.SendRequested = transfer.AskedAgain; // layout.send during a send runs after it
        EndTransfer(deck);
        deck.Failure = null;
        deck.FailedOn = null;
        _log.Write(LogLevel.Info, $"layouts: {record.DeviceId} has {sent.LayoutId} r{transfer.Revision}");
        if (!TryPersist(deck))
            (record.Layout, record.SyncedRevision, record.Edited, record.SendRequested) = before;
        Evaluate(deck, user: false);
        Report(deck);
    }

    // icons

    private void UploadMissingIcon(Deck deck)
    {
        var failures = deck.IconFailures(deck.StateToken);
        var candidates = deck.State!.MissingIcons
            .Where(id => IconFile.IsUploadedId(id) && !failures.Contains(id) && _store.HasIcon(id))
            .Distinct(StringComparer.Ordinal)
            .ToList();
        if (candidates.Count == 0) return;
        var id = candidates[0];
        byte[]? data;
        try
        {
            data = _store.ReadIcon(id);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            data = null;
        }
        if (data is null)
        {
            failures.Add(id);
            UploadMissingIcon(deck);
            return;
        }
        var transfer = NewTransfer(deck, TransferKind.Icon);
        transfer.IconId = id;
        transfer.IconData = data;
        _log.Write(LogLevel.Info, $"layouts: {deck.Record.DeviceId} uploading icon {id} ({data.Length} bytes)");
        SendIconChunk(deck, transfer);
    }

    private void SendIconChunk(Deck deck, Transfer transfer)
    {
        var data = transfer.IconData!;
        var length = Math.Min(IconFile.ChunkBytes, data.Length - transfer.Offset);
        var body = new Envelope
        {
            IconChunk = new IconChunk
            {
                IconId = transfer.IconId,
                Offset = (uint)transfer.Offset,
                TotalSize = (uint)data.Length,
                Data = Google.Protobuf.ByteString.CopyFrom(data, transfer.Offset, length),
            },
        };
        Issue(deck, transfer, body, confirm: true);
    }

    // pull

    private void StartPull(Deck deck)
    {
        var transfer = NewTransfer(deck, TransferKind.Pull);
        transfer.PullBase = deck.State!.Clone();
        _log.Write(LogLevel.Info, $"layouts: {deck.Record.DeviceId} reading {transfer.PullBase.LayoutId} r{transfer.PullBase.Revision}, {transfer.PullBase.PageCount} pages");
        PullNextPage(deck, transfer);
    }

    private void PullNextPage(Deck deck, Transfer transfer)
    {
        var pullBase = transfer.PullBase!;
        if (transfer.Pages.Count < pullBase.PageCount)
        {
            var index = (uint)transfer.Pages.Count;
            transfer.ExpectPage = index;
            Issue(deck, transfer, new Envelope { LayoutPageRequest = new LayoutPageRequest { Revision = pullBase.Revision, Index = index } }, confirm: false);
            return;
        }
        PagesComplete(deck, transfer);
    }

    private void PullAnswered(Deck deck, Transfer transfer, Envelope answer)
    {
        transfer.Timer?.Dispose();
        transfer.Timer = null;
        if (answer.BodyCase == Envelope.BodyOneofCase.LayoutPage)
        {
            transfer.Pages.Add(answer.LayoutPage.Page ?? new Page());
            transfer.ExpectPage = null;
            PullNextPage(deck, transfer);
            return;
        }
        var chunk = answer.IconChunk;
        transfer.ExpectChunk = null;
        var expected = transfer.IconBuffer.Count;
        if (chunk.Data.Length == 0 || chunk.TotalSize > IconFile.MaxBytes || expected + chunk.Data.Length > chunk.TotalSize)
        {
            _log.Write(LogLevel.Warning, $"layouts: {deck.Record.DeviceId} sent a bad chunk of {chunk.IconId}");
            transfer.PullIcons!.Dequeue();
            transfer.IconBuffer.Clear();
            PullNextIcon(deck, transfer);
            return;
        }
        transfer.IconBuffer.AddRange(chunk.Data);
        if (transfer.IconBuffer.Count < chunk.TotalSize)
        {
            RequestIcon(deck, transfer);
            return;
        }
        var id = transfer.PullIcons!.Dequeue();
        try
        {
            if (!_store.PutIcon(id, transfer.IconBuffer.ToArray()))
                _log.Write(LogLevel.Warning, $"layouts: icon {id} from {deck.Record.DeviceId} does not fit its id");
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            _log.Write(LogLevel.Warning, $"layouts: cannot store icon {id} ({ex.GetType().Name})");
        }
        transfer.IconBuffer.Clear();
        transfer.IconsFetched++;
        PullNextIcon(deck, transfer);
    }

    private void PagesComplete(Deck deck, Transfer transfer)
    {
        var record = deck.Record;
        if (transfer.SavedDuring)
        {
            // Never lose the user's work: an edit saved during the pull wins over what was read; decide again.
            _log.Write(LogLevel.Info, $"layouts: {record.DeviceId} edited during the pull; the deck's layout is not stored");
            EndTransfer(deck);
            Evaluate(deck, user: false);
            return;
        }
        var pullBase = transfer.PullBase!;
        var fromDefault = pullBase.LayoutId is "" or LayoutDocument.DefaultLayoutId;
        var doc = new LayoutDocument(fromDefault ? NewLayoutId() : pullBase.LayoutId, pullBase.Revision, pullBase.StartPageId, transfer.Pages,
            pullBase.Rotation, pullBase.Wallpaper, pullBase.Transition);
        var before = (record.Layout, record.SyncedRevision, record.Edited, record.SendRequested);
        record.Layout = doc;
        record.SyncedRevision = fromDefault ? 0 : pullBase.Revision;
        record.Edited = false;
        record.SendRequested = false;
        if (!TryPersist(deck))
        {
            (record.Layout, record.SyncedRevision, record.Edited, record.SendRequested) = before;
            Fail(deck, SyncError.Rejected);
            return;
        }
        _log.Write(LogLevel.Info, $"layouts: {record.DeviceId} stored {doc.LayoutId} r{doc.Revision} from the deck");
        Raise(() => LayoutChanged?.Invoke(record.DeviceId, doc));
        var missingOnDeck = pullBase.MissingIcons.ToHashSet(StringComparer.Ordinal);
        transfer.PullIcons = new Queue<string>(doc.UploadedIcons().Where(id => !missingOnDeck.Contains(id) && !_store.HasIcon(id)));
        transfer.IconsToFetch = transfer.PullIcons.Count;
        PullNextIcon(deck, transfer);
    }

    private void PullNextIcon(Deck deck, Transfer transfer)
    {
        if (transfer.PullIcons!.Count == 0)
        {
            FinishPull(deck);
            return;
        }
        RequestIcon(deck, transfer);
    }

    private void RequestIcon(Deck deck, Transfer transfer)
    {
        var id = transfer.PullIcons!.Peek();
        var offset = (uint)transfer.IconBuffer.Count;
        transfer.ExpectChunk = (id, offset);
        Issue(deck, transfer, new Envelope { IconRequest = new IconRequest { IconId = id, Offset = offset } }, confirm: false);
    }

    private void FinishPull(Deck deck)
    {
        EndTransfer(deck);
        deck.Failure = null;
        deck.FailedOn = null;
        Evaluate(deck, user: false);
    }

    // ---- state for the UI ----

    private SyncInfo ComputeSync(Deck deck)
    {
        var record = deck.Record;
        if (deck.Transfer is { } t)
        {
            return t.Kind switch
            {
                TransferKind.Send => new SyncInfo(SyncState.Sending, Fraction(Math.Max(0, t.Step - 1), t.Document!.Pages.Count + 2)),
                TransferKind.Pull => new SyncInfo(SyncState.Pulling, t.PullIcons is null
                    ? Fraction(t.Pages.Count, (int)t.PullBase!.PageCount)
                    : Fraction(t.IconsFetched, t.IconsToFetch)),
                _ => Settled(deck), // icon uploads do not change the state (EDITOR.md)
            };
        }
        return Settled(deck);
    }

    private static SyncInfo Settled(Deck deck)
    {
        var record = deck.Record;
        if (deck.Conflict) return new SyncInfo(SyncState.Conflict);
        if (deck.Failure is { } failure) return new SyncInfo(SyncState.Failed, null, failure);
        if (record.Layout is null) return SyncInfo.None;
        if (record.SendRequested) return new SyncInfo(SyncState.Pending);
        var equal = record.SyncedRevision > 0 && !record.Edited
                    && (deck.State is null || (deck.State.LayoutId == record.Layout.LayoutId && deck.State.Revision == record.SyncedRevision));
        return equal ? new SyncInfo(SyncState.Synced, null, deck.IconError) : new SyncInfo(SyncState.Draft);
    }

    private static double Fraction(int done, int total) => total <= 0 ? 0 : Math.Clamp((double)done / total, 0, 1);

    private void Report(Deck deck)
    {
        var sync = ComputeSync(deck);
        if (sync == deck.Reported) return;
        deck.Reported = sync;
        Raise(() => SyncChanged?.Invoke(deck.Record.DeviceId, sync));
    }

    private IReadOnlyList<DeviceInfo> ListDevices() => _decks.Values
        .OrderBy(d => d.Record.DeviceId, StringComparer.Ordinal)
        .Select(d => new DeviceInfo(
            d.Record.DeviceId,
            NameOf(d.Record.DeviceId),
            d.Record.Hello?.Clone(),
            d.Snapshot is not null,
            d.Snapshot?.ActiveLink,
            d.Record.Hello is { } hello && hello.ProtocolVersion != SessionCore.CurrentProtocolVersion,
            ComputeSync(d)))
        .ToList();

    private void UpdateNames()
    {
        _names = _decks.Values.ToImmutableDictionary(
            d => d.Record.DeviceId,
            d => d.Record.Name ?? DeckNames.Default(d.Record.DeviceId, DefaultNameFormat),
            StringComparer.Ordinal);
    }

    private void RaiseDevicesChanged() => Raise(() => DevicesChanged?.Invoke());

    private void Raise(Action action)
    {
        try
        {
            action();
        }
        catch (Exception ex)
        {
            _log.Write(LogLevel.Error, $"layouts: event handler threw {ex.GetType().Name}");
        }
    }

    /// <summary>Writes the deck's file; on failure undoes the change in memory and answers <c>storage</c>.</summary>
    private void Persist(Deck deck, Action undo)
    {
        if (TryPersist(deck)) return;
        undo();
        throw new BridgeException(BridgeError.Storage, "cannot write the deck's file");
    }

    private bool TryPersist(Deck deck)
    {
        try
        {
            _store.SaveDeck(deck.Record);
            return true;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            _log.Write(LogLevel.Error, $"layouts: cannot write {deck.Record.DeviceId} ({ex.GetType().Name})");
            return false;
        }
    }

    private static string NewLayoutId() => Guid.NewGuid().ToString("D");

    private sealed class Deck(DeckRecord record)
    {
        private readonly Dictionary<LinkToken, HashSet<string>> _iconFailures = [];

        public DeckRecord Record { get; } = record;
        public DeckSnapshot? Snapshot { get; set; }
        public LayoutState? State { get; set; }
        public LinkToken StateToken { get; set; }
        public Transfer? Transfer { get; set; }
        public bool Conflict { get; set; }
        public SyncError? Failure { get; set; }
        public LinkToken? FailedOn { get; set; }
        /// <summary>The user's <c>layout.resolve</c> choice, until its send or pull starts.</summary>
        public Resolution Resolution { get; set; }
        public SyncError? IconError { get; set; }
        public SyncInfo? Reported { get; set; }

        /// <summary>Icons answered with Error on this link: not retried on it.</summary>
        public HashSet<string> IconFailures(LinkToken token)
        {
            if (!_iconFailures.TryGetValue(token, out var set)) _iconFailures[token] = set = new HashSet<string>(StringComparer.Ordinal);
            return set;
        }
    }

    private sealed class Transfer(TransferKind kind, LinkToken token, long id)
    {
        public TransferKind Kind { get; } = kind;
        public LinkToken Token { get; } = token;
        public long Id { get; } = id;

        /// <summary>Number of the message being sent; answers to older steps are ignored.</summary>
        public int Step { get; set; }
        public bool InFlight { get; set; }
        public uint AwaitSeq { get; set; }
        public HashSet<uint> Seqs { get; } = [];
        public List<Error> Errors { get; } = [];
        public ITimer? Timer { get; set; }

        // send
        public LayoutDocument? Document { get; set; }
        public uint Revision { get; set; }
        public bool AskedAgain { get; set; }

        // icon upload
        public string? IconId { get; set; }
        public byte[]? IconData { get; set; }
        public int Offset { get; set; }

        // pull
        public LayoutState? PullBase { get; set; }
        public List<Page> Pages { get; } = [];
        public bool SavedDuring { get; set; }
        public uint? ExpectPage { get; set; }
        public (string Id, uint Offset)? ExpectChunk { get; set; }
        public Envelope? Answer { get; set; }
        public Queue<string>? PullIcons { get; set; }
        public List<byte> IconBuffer { get; } = [];
        public int IconsToFetch { get; set; }
        public int IconsFetched { get; set; }

        public bool Expects(Envelope envelope) => envelope.BodyCase switch
        {
            Envelope.BodyOneofCase.LayoutPage => ExpectPage is { } index && envelope.LayoutPage.Index == index
                                                 && envelope.LayoutPage.Revision == PullBase!.Revision,
            Envelope.BodyOneofCase.IconChunk => ExpectChunk is { } chunk && envelope.IconChunk.IconId == chunk.Id
                                                && envelope.IconChunk.Offset == chunk.Offset,
            _ => false,
        };
    }
}
