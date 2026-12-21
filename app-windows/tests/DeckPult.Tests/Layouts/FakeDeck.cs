using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Protocol;
using Google.Protobuf;

namespace DeckPult.Tests.Layouts;

/// <summary>
/// One deck behind <see cref="IDeckLinks"/>, in memory, following docs/EDITOR.md and LINK.md like the virtual deck:
/// stages a layout, commits it and answers <c>LayoutState</c> (before the commit's <c>Pong</c>), stores icons, answers
/// read-back requests, and acknowledges on every envelope it sends. Answers are raised synchronously inside
/// <see cref="SendTrackedAsync"/>, unless <see cref="Hold"/> is set (then they wait for <see cref="Release"/>).
/// </summary>
public sealed class FakeDeck : IDeckLinks
{
    private static long s_nextSession = 1_000_000;
    private readonly object _gate = new();
    private readonly List<Link> _links = [];
    private readonly List<Action> _held = [];
    private (LayoutBegin Begin, Page?[] Pages)? _staged;
    private (string Id, byte[] Data, int Received)? _pendingIcon;

    public FakeDeck(string deviceId = "dp-a1b2c3d4e5f6", string boardId = "esp32-2424s012", uint protocol = 1)
    {
        Hello = new Hello
        {
            ProtocolVersion = protocol,
            FirmwareVersion = "0.3.0",
            DeviceId = deviceId,
            BoardId = boardId,
            Width = 240,
            Height = 240,
            Shape = ScreenShape.Round,
            Capabilities = new Capabilities { UsbHid = true, Ble = true, Wifi = true },
        };
    }

    public Hello Hello { get; }
    public string DeviceId => Hello.DeviceId;

    // The deck's layout and icons.
    public string LayoutId { get; set; } = "";
    public uint Revision { get; set; }
    public string StartPageId { get; set; } = "";
    public uint Rotation { get; set; }
    public List<Page> Pages { get; set; } = [];
    public Dictionary<string, byte[]> Icons { get; } = new(StringComparer.Ordinal);
    public int IconSpace { get; set; } = int.MaxValue;

    /// <summary>Every message the host sent, in order.</summary>
    public List<Envelope> Received { get; } = [];

    /// <summary>The link each of <see cref="Received"/> came on.</summary>
    public List<LinkKind> ReceivedOn { get; } = [];

    /// <summary>Answer this message with Error of the given code instead of handling it.</summary>
    public Func<Envelope, ErrorCode?>? Reject { get; set; }

    /// <summary>Swallow this message: no answer, no ack.</summary>
    public Func<Envelope, bool>? Drop { get; set; }

    /// <summary>Do not send LayoutState after a commit (a broken deck).</summary>
    public bool SilentCommit { get; set; }

    /// <summary>Keep answers until <see cref="Release"/>.</summary>
    public bool Hold { get; set; }

    public event Action? Changed;
    public event Action<DeckMessage>? MessageReceived;
    public event Action<DeckAck>? AckReceived;
    public event Action<string>? SessionStarted;

    public IReadOnlyList<DeckSnapshot> Decks
    {
        get
        {
            lock (_gate) return Snapshot() is { } s ? [s] : [];
        }
    }

    public DeckSnapshot? Find(string deviceId)
    {
        lock (_gate) return deviceId == DeviceId ? Snapshot() : null;
    }

    public LinkToken? Token(LinkKind kind)
    {
        lock (_gate) return _links.FirstOrDefault(l => l.Kind == kind)?.Token;
    }

    /// <summary>A link comes up: Hello, HelloAck, then LayoutState on the best link (LINK.md rule 6).</summary>
    public void Connect(LinkKind kind = LinkKind.Usb)
    {
        lock (_gate)
        {
            _links.RemoveAll(l => l.Kind == kind);
            _links.Add(new Link(kind, new LinkToken(Interlocked.Increment(ref s_nextSession), 0)));
            _staged = null;
            _pendingIcon = null;
            Changed?.Invoke();
            SessionStarted?.Invoke(DeviceId);
            SendLayoutState(Best()!, ack: 2);
        }
    }

    /// <summary>A link goes down; if it was the best one, LayoutState follows on the new best link.</summary>
    public void Disconnect(LinkKind kind = LinkKind.Usb)
    {
        lock (_gate)
        {
            var wasBest = Best()?.Kind == kind;
            _links.RemoveAll(l => l.Kind == kind);
            _staged = null; // a lost link discards a half-sent layout
            _pendingIcon = null;
            _held.Clear();
            Changed?.Invoke();
            // Another link became the best one: the deck tells its state there (proto: LayoutState).
            if (wasBest && Best() is { } best) SendLayoutState(best, best.LastSeq);
        }
    }

    /// <summary>Sends LayoutState again on the best link (as after an icon or another host's commit).</summary>
    public void AnnounceState()
    {
        lock (_gate)
        {
            if (Best() is { } link) SendLayoutState(link, link.LastSeq);
        }
    }

    /// <summary>Delivers the held answers; with <paramref name="keepHolding"/> later ones are held again.</summary>
    public void Release(bool keepHolding = false)
    {
        List<Action> held;
        lock (_gate)
        {
            Hold = keepHolding;
            held = [.. _held];
            _held.Clear();
            foreach (var answer in held) answer();
        }
    }

    public List<string> MissingIcons()
    {
        lock (_gate) return UsedIcons().Where(id => !Icons.ContainsKey(id)).Take(64).ToList();
    }

    public Task<SentMessage> SendTrackedAsync(string deviceId, Envelope body, LinkToken? only = null,
        CancellationToken cancellationToken = default)
    {
        lock (_gate)
        {
            var link = only is { } token ? _links.FirstOrDefault(l => l.Token == token) : Best();
            if (deviceId != DeviceId || link is null) return Task.FromResult(SentMessage.NotSent(SendResult.Closed));
            if (Hello.ProtocolVersion != SessionCore.CurrentProtocolVersion
                && body.BodyCase is not (Envelope.BodyOneofCase.Ping or Envelope.BodyOneofCase.Pong or Envelope.BodyOneofCase.Error))
                return Task.FromResult(SentMessage.NotSent(SendResult.NotReady));
            var seq = ++link.LastSeq;
            var envelope = body.Clone();
            envelope.Seq = seq;
            Received.Add(envelope);
            ReceivedOn.Add(link.Kind);
            if (Drop?.Invoke(envelope) != true) Handle(link, envelope);
            return Task.FromResult(new SentMessage(SendResult.Sent, link.Kind, link.Token, seq));
        }
    }

    private void Handle(Link link, Envelope envelope)
    {
        var seq = envelope.Seq;
        if (Reject?.Invoke(envelope) is { } code)
        {
            if (envelope.BodyCase == Envelope.BodyOneofCase.IconChunk) _pendingIcon = null;
            Answer(link, new Envelope { Error = new Error { Code = code, InReplyTo = seq } }, seq);
            return;
        }
        switch (envelope.BodyCase)
        {
            case Envelope.BodyOneofCase.Ping:
                Answer(link, new Envelope { Pong = new Pong() }, seq);
                break;
            case Envelope.BodyOneofCase.LayoutBegin:
                _staged = (envelope.LayoutBegin, new Page?[envelope.LayoutBegin.PageCount]);
                break;
            case Envelope.BodyOneofCase.LayoutPage:
            {
                var page = envelope.LayoutPage;
                if (_staged is not { } staged || page.Revision != staged.Begin.Revision || page.Index >= staged.Pages.Length)
                    Fail(link, ErrorCode.BadLayout, seq);
                else staged.Pages[page.Index] = page.Page;
                break;
            }
            case Envelope.BodyOneofCase.LayoutCommit:
                Commit(link, envelope.LayoutCommit.Revision, seq);
                break;
            case Envelope.BodyOneofCase.IconChunk:
                IconChunk(link, envelope.IconChunk, seq);
                break;
            case Envelope.BodyOneofCase.LayoutPageRequest:
            {
                var request = envelope.LayoutPageRequest;
                if (request.Revision != Revision) Fail(link, ErrorCode.BadLayout, seq);
                else if (request.Index >= Pages.Count) Fail(link, ErrorCode.UnknownPage, seq);
                else Answer(link, new Envelope { LayoutPage = new LayoutPage { Revision = Revision, Index = request.Index, Page = Pages[(int)request.Index] } }, seq);
                break;
            }
            case Envelope.BodyOneofCase.IconRequest:
            {
                var request = envelope.IconRequest;
                if (!Icons.TryGetValue(request.IconId, out var icon) || request.Offset >= icon.Length) Fail(link, ErrorCode.UnknownIcon, seq);
                else
                {
                    var length = Math.Min(IconFile.ChunkBytes, icon.Length - (int)request.Offset);
                    Answer(link, new Envelope
                    {
                        IconChunk = new IconChunk
                        {
                            IconId = request.IconId, Offset = request.Offset, TotalSize = (uint)icon.Length,
                            Data = ByteString.CopyFrom(icon, (int)request.Offset, length),
                        },
                    }, seq);
                }
                break;
            }
        }
    }

    private void Commit(Link link, uint revision, uint seq)
    {
        var staged = _staged;
        _staged = null;
        if (staged is not { } s || s.Begin.Revision != revision || s.Pages.Any(p => p is null))
        {
            Fail(link, ErrorCode.BadLayout, seq);
            return;
        }
        LayoutId = s.Begin.LayoutId;
        Revision = revision;
        StartPageId = s.Begin.StartPageId;
        Rotation = s.Begin.Rotation;
        Pages = s.Pages.Select(p => p!).ToList();
        var used = UsedIcons().ToHashSet();
        foreach (var id in Icons.Keys.Where(id => !used.Contains(id)).ToList()) Icons.Remove(id);
        if (!SilentCommit) SendLayoutState(link, seq);
    }

    private void IconChunk(Link link, IconChunk chunk, uint seq)
    {
        if (!IconFile.IsUploadedId(chunk.IconId) || chunk.Data.Length is 0 or > IconFile.ChunkBytes || chunk.TotalSize > IconFile.MaxBytes)
        {
            _pendingIcon = null;
            Fail(link, ErrorCode.BadIconChunk, seq);
            return;
        }
        if (chunk.Offset == 0) _pendingIcon = (chunk.IconId, new byte[chunk.TotalSize], 0);
        if (_pendingIcon is not { } pending || pending.Id != chunk.IconId || chunk.Offset != pending.Received
            || chunk.TotalSize != pending.Data.Length || chunk.Offset + chunk.Data.Length > chunk.TotalSize)
        {
            _pendingIcon = null;
            Fail(link, ErrorCode.BadIconChunk, seq);
            return;
        }
        chunk.Data.CopyTo(pending.Data, (int)chunk.Offset);
        pending.Received += chunk.Data.Length;
        _pendingIcon = pending;
        if (pending.Received < pending.Data.Length) return;
        _pendingIcon = null;
        if (IconFile.Problem(pending.Id, pending.Data) is not null)
        {
            Fail(link, ErrorCode.BadIconChunk, seq);
            return;
        }
        if (Icons.Where(i => i.Key != pending.Id).Sum(i => i.Value.Length) + pending.Data.Length > IconSpace)
        {
            Fail(link, ErrorCode.StorageFull, seq);
            return;
        }
        Icons[pending.Id] = pending.Data;
        SendLayoutState(link, seq);
    }

    private void SendLayoutState(Link link, uint ack)
    {
        var state = new LayoutState { LayoutId = LayoutId, Revision = Revision, PageCount = (uint)Pages.Count, StartPageId = StartPageId, Rotation = Rotation };
        state.MissingIcons.AddRange(UsedIcons().Where(id => !Icons.ContainsKey(id)).Take(64));
        Answer(link, new Envelope { LayoutState = state }, ack);
    }

    private void Fail(Link link, ErrorCode code, uint seq) =>
        Answer(link, new Envelope { Error = new Error { Code = code, InReplyTo = seq } }, seq);

    /// <summary>The deck sends one envelope: its body (if the registry delivers it), then its ack.</summary>
    private void Answer(Link link, Envelope envelope, uint ack)
    {
        void Deliver()
        {
            if (!_links.Contains(link)) return;
            if (envelope.BodyCase is not (Envelope.BodyOneofCase.Pong or Envelope.BodyOneofCase.None))
                MessageReceived?.Invoke(new DeckMessage(DeviceId, link.Kind, envelope, link.Token));
            if (ack > 0) AckReceived?.Invoke(new DeckAck(DeviceId, link.Token, ack));
        }

        if (Hold) _held.Add(Deliver);
        else Deliver();
    }

    public int HeldCount
    {
        get
        {
            lock (_gate) return _held.Count;
        }
    }

    private IEnumerable<string> UsedIcons() => Pages
        .SelectMany(p => p.Tiles)
        .SelectMany(t => new[] { t.IconId, t.ToggleOn?.IconId ?? "" })
        .Where(IconFile.IsUploadedId)
        .Distinct();

    private Link? Best() => _links.OrderBy(l => l.Kind).FirstOrDefault();

    private DeckSnapshot? Snapshot()
    {
        var best = Best();
        if (best is null) return null;
        return new DeckSnapshot(DeviceId, Hello, best.Kind, _links.Select(l => l.Kind).Order().ToList(),
            Hello.ProtocolVersion != SessionCore.CurrentProtocolVersion, best.Token);
    }

    private sealed class Link(LinkKind kind, LinkToken token)
    {
        public LinkKind Kind { get; } = kind;
        public LinkToken Token { get; } = token;
        public uint LastSeq { get; set; } = 2; // after the opening Ping and HelloAck
    }
}
