using System.Text.Json.Nodes;
using DeckPult.Core.Link;
using DeckPult.Core.Plugins;
using DeckPult.Protocol;

namespace DeckPult.Tests.Actions;

public class DeckQuestionsTests
{
    private const string Deck = "dp-feedface0001";
    private readonly FakeActionLinks _links = new();
    private readonly List<string> _opened = [];
    private readonly DeckQuestions _questions;

    public DeckQuestionsTests()
    {
        var hello = new Hello { DeviceId = Deck, Capabilities = new Capabilities { Questions = true } };
        _links.DeckList.Add(new DeckSnapshot(Deck, hello, LinkKind.Usb, [LinkKind.Usb], false));
        _questions = new DeckQuestions(_links, new("Question", "Back", "Next", "Open app"), _ => ["requests"], _opened.Add);
    }

    private static AgentQuestion Tea => new("q1", "antigravity", "Antigravity · garden", "Tea or coffee?");
    private static AgentQuestion Blue => new("q2", "claude", "Claude · bench", "Blue?");

    private Question Shown => _links.Sent.Last().Body.Question;

    private void Press(string id, QuestionAction action) =>
        _links.Emit(Deck, new Envelope { QuestionAnswer = new QuestionAnswer { Id = id, Action = action } });

    [Fact]
    public void AQuestionIsShownWithAKeyThatOpensItsAgent()
    {
        _questions.Set([Tea]);
        Assert.Equal(("q1", "Antigravity · garden", "Tea or coffee?", "Open app", ""),
            (Shown.Id, Shown.Source, Shown.Text, Shown.Open, Shown.Next));
        Assert.Empty(Shown.Answers);
        Assert.Equal(["requests"], Shown.PageIds);
        Assert.False(Shown.Show);
        Assert.Equal("Antigravity", Shown.Title);

        Press("q1", QuestionAction.Open);
        Assert.Equal(["antigravity"], _opened);
        Assert.Equal("q1", Shown.Id);

        _questions.Set([]);
        Assert.Equal("", Shown.Id);
        var sent = _links.Sent.Count;
        Press("q1", QuestionAction.Open); // too late
        Assert.Equal(["antigravity"], _opened);
        Assert.Equal(sent, _links.Sent.Count); // and the deck already knows that nothing waits
    }

    [Fact]
    public void TwoAgentsTakeTurnsAndTheTileOpensTheQuestion()
    {
        _questions.Set([Tea, Blue]);
        Assert.Equal(("Antigravity · garden · 1/2", "Next"), (Shown.Source, Shown.Next));
        Press("q1", QuestionAction.Next);
        Assert.Equal(("q2", "Claude · bench · 2/2"), (Shown.Id, Shown.Source));
        _questions.Open(Deck);
        Assert.True(Shown.Show);
        // The one that was chosen goes: the other one shows.
        _questions.Set([Tea]);
        Assert.Equal("q1", Shown.Id);
    }

    [Fact]
    public void ADeckThatCannotShowQuestionsGetsNone()
    {
        _links.DeckList[0] = _links.DeckList[0] with { Hello = new Hello { DeviceId = Deck, Capabilities = new Capabilities() } };
        _questions.Set([Tea]);
        Assert.Empty(_links.Sent);
    }

    [Fact]
    public void AQuestionOfThePluginIsReadAndABadOneIsNot()
    {
        var json = JsonNode.Parse("""{"id":"q7","agent":"codex","project":"Codex · x","text":"Go?","answers":[{"text":"Yes"}]}""")!.AsObject();
        Assert.Equal(new AgentQuestion("q7", "codex", "Codex · x", "Go?"), AgentQuestion.FromJson(json));
        Assert.Null(AgentQuestion.FromJson(JsonNode.Parse("""{"id":"q7","text":""}""")!.AsObject()));
    }

    [Fact]
    public void LongTextsAreCutToTheDecksBytes() => Assert.True(System.Text.Encoding.UTF8.GetByteCount(DeckQuestions.Fit(new string('ї', 400), 255)) <= 255);
}
