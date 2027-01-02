using System.Text;
using DeckPult.Core.Link;
using DeckPult.Protocol;

namespace DeckPult.Core.Plugins;

/// <summary>
/// Shows the agents' questions on the decks, with a key that opens the agent's app (D-071). The Mac app can also answer
/// Claude's; this one shows and opens only.
/// </summary>
public sealed class DeckQuestions : IDisposable
{
    public sealed record Texts(string Title, string Back, string Next, string OpenApp);

    private readonly object _gate = new();
    private readonly IDeckLinks _links;
    private readonly Texts _texts;
    private readonly Func<string, IReadOnlyList<string>> _pages;
    private readonly Action<string> _openAgent;
    private IReadOnlyList<AgentQuestion> _questions = [];
    private readonly Dictionary<string, string> _chosen = new(StringComparer.Ordinal);
    private readonly Dictionary<string, Question> _sent = new(StringComparer.Ordinal);

    /// <param name="pages">Pages of a deck on which a question opens by itself.</param>
    public DeckQuestions(IDeckLinks links, Texts texts, Func<string, IReadOnlyList<string>> pages, Action<string> openAgent)
    {
        _links = links;
        _texts = texts;
        _pages = pages;
        _openAgent = openAgent;
        _links.MessageReceived += OnMessage;
    }

    public void Dispose() => _links.MessageReceived -= OnMessage;

    /// <summary>Everything that waits now, oldest first.</summary>
    public void Set(IReadOnlyList<AgentQuestion> questions)
    {
        lock (_gate)
        {
            _questions = questions;
            foreach (var deck in _links.Decks) Send(deck.DeviceId);
        }
    }

    /// <summary>A tile's key: opens the question on this deck, whatever page it shows.</summary>
    public void Open(string deviceId)
    {
        lock (_gate) Send(deviceId, show: true);
    }

    private void OnMessage(DeckMessage message)
    {
        lock (_gate)
        {
            var deck = message.DeviceId;
            switch (message.Envelope.BodyCase)
            {
                case Envelope.BodyOneofCase.LayoutState: // a deck (or its link) is new: it knows no question
                    _sent.Remove(deck);
                    Send(deck);
                    break;
                case Envelope.BodyOneofCase.QuestionAnswer:
                    var answer = message.Envelope.QuestionAnswer;
                    var at = _questions.ToList().FindIndex(q => q.Id == answer.Id);
                    if (at >= 0 && answer.Action == QuestionAction.Open) _openAgent(_questions[at].Agent);
                    if (at >= 0 && answer.Action == QuestionAction.Next) _chosen[deck] = _questions[(at + 1) % _questions.Count].Id;
                    if (answer.Action == QuestionAction.Close) break;
                    // The keys rest until the next question: send it (again).
                    _sent.Remove(deck);
                    Send(deck);
                    break;
            }
        }
    }

    private void Send(string deviceId, bool show = false)
    {
        if (_links.Find(deviceId) is not { VersionMismatch: false } deck || deck.Hello.Capabilities?.Questions != true) return;
        var message = new Question();
        var at = _chosen.TryGetValue(deviceId, out var chosen) ? _questions.ToList().FindIndex(q => q.Id == chosen) : -1;
        if (at < 0 && _questions.Count > 0) at = 0;
        if (at >= 0)
        {
            var question = _questions[at];
            var source = _questions.Count > 1 ? $"{question.Source} · {at + 1}/{_questions.Count}" : question.Source;
            message.Id = question.Id;
            // The panel's title names the agent: <c>Title</c> is Claude's.
            message.Title = Fit(question.Agent == "codex" ? "Codex" : question.Agent == "antigravity" ? "Antigravity" : _texts.Title, 47);
            message.Source = Fit(source, 63);
            message.Text = Fit(question.Text, 255);
            message.Back = Fit(_texts.Back, 47);
            message.Open = Fit(_texts.OpenApp, 47);
            if (_questions.Count > 1) message.Next = Fit(_texts.Next, 47);
            message.PageIds.Add(_pages(deviceId).Where(p => Encoding.UTF8.GetByteCount(p) <= 23).Take(4));
        }
        if (!show && message.Equals(_sent.GetValueOrDefault(deviceId) ?? new Question())) return;
        _sent[deviceId] = message;
        var body = message.Clone();
        body.Show = show && body.Id.Length > 0;
        _ = _links.SendTrackedAsync(deviceId, new Envelope { Question = body });
    }

    /// <summary>Cut to the deck's limit in bytes, with letters its fonts lack replaced or left out.</summary>
    public static string Fit(string text, int limit)
    {
        var clean = new StringBuilder();
        foreach (var rune in text.Normalize(NormalizationForm.FormC).EnumerateRunes())
        {
            var c = rune.Value;
            if (c == 0x451) clean.Append('е');
            else if (c == 0x401) clean.Append('Е');
            else if (c is >= 0x20 and <= 0x7E or >= 0xA0 and <= 0xFF or 0x1E9E or 0x2BC or 0x404 or 0x406 or 0x407
                or >= 0x410 and <= 0x44F or 0x454 or 0x456 or 0x457 or 0x490 or 0x491 or 0x2013 or 0x2014
                or >= 0x2018 and <= 0x201A or >= 0x201C and <= 0x201E or 0x2022 or 0x2026 or 0x20AC or 0x2116) clean.Append(rune.ToString());
            else clean.Append(' ');
        }
        var words = string.Join(' ', clean.ToString().Split(' ', StringSplitOptions.RemoveEmptyEntries));
        return Encoding.UTF8.GetByteCount(words) <= limit ? words : Utf8Text.Truncate(words, limit - 3) + "…";
    }
}
