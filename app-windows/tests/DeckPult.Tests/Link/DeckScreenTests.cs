using DeckPult.Core.Link;
using DeckPult.Protocol;
using DeckPult.Tests.Actions;
using Xunit;

namespace DeckPult.Tests.Link;

public sealed class DeckScreenTests
{
    private const string Dev = "dp-112233445566";

    private static DeckSnapshot Deck(bool mismatch) => new(Dev, new Hello { DeviceId = Dev }, LinkKind.Usb, [LinkKind.Usb], mismatch);

    [Fact]
    public async Task OffAndWakeAreSentToThatDeck()
    {
        var links = new FakeActionLinks();
        links.DeckList.Add(Deck(mismatch: false));
        await DeckScreen.SetAsync(links, Dev, on: false);
        await DeckScreen.SetAsync(links, Dev, on: true);
        Assert.Equal([false, true], links.Sent.Select(s => s.Body.ScreenPower.On));
        Assert.All(links.Sent, s => Assert.Equal(Envelope.BodyOneofCase.ScreenPower, s.Body.BodyCase));
    }

    [Fact]
    public async Task NothingIsSentToAnUnknownDeckOrOneWithOtherFirmware()
    {
        var links = new FakeActionLinks();
        Assert.False(await DeckScreen.SetAsync(links, Dev, on: false));
        links.DeckList.Add(Deck(mismatch: true));
        Assert.False(await DeckScreen.SetAsync(links, Dev, on: false));
        Assert.Empty(links.Sent);
    }
}
