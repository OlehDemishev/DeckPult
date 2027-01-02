using System.Text;
using DeckPult.Core.Actions;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;
using DeckPult.Protocol;

namespace DeckPult.Tests;

public sealed class WebDeckTests
{
    private static string Head(string line, string host, string extra = "") => $"{line}\r\nHost: {host}\r\n{extra}\r\n";

    private const string Upgrade = "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n" +
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n";

    [Theory]
    [InlineData("GET / HTTP/1.1", "pc.local:47800", "", UpgradeOutcome.Page)]
    [InlineData("GET /assets/app.js HTTP/1.1", "192.168.1.5:47800", "", UpgradeOutcome.Page)]
    [InlineData("GET / HTTP/1.1", "evil.example", "", UpgradeOutcome.BadRequest)]
    [InlineData("POST / HTTP/1.1", "pc.local", "", UpgradeOutcome.BadRequest)]
    [InlineData("GET /deck HTTP/1.1", "pc.local:47800", "Origin: http://pc.local:47800\r\n" + Upgrade, UpgradeOutcome.Accept)]
    [InlineData("GET /deck HTTP/1.1", "pc.local:47800", "Origin: http://evil.example\r\n" + Upgrade, UpgradeOutcome.Forbidden)]
    [InlineData("GET /deck HTTP/1.1", "evil.example", "Origin: http://evil.example\r\n" + Upgrade, UpgradeOutcome.Forbidden)]
    public void OnlyTheOwnPageMayAskAndConnect(string line, string host, string extra, UpgradeOutcome expected)
    {
        Assert.Equal(expected, WebSocketUpgrade.Check(Head(line, host, extra), "/deck", out _, out _, webDeck: true));
        // Without a web deck no browser gets anything.
        Assert.NotEqual(UpgradeOutcome.Page, WebSocketUpgrade.Check(Head(line, host, extra), "/deck", out _));
    }

    [Fact]
    public void OnlyTheBuiltFilesAreHandedOut()
    {
        var folder = Directory.CreateTempSubdirectory("deckpult-web").FullName;
        try
        {
            Assert.Null(WebDeckFiles.Load(folder));
            File.WriteAllText(Path.Combine(folder, "index.html"), "<p>deck</p>");
            var files = WebDeckFiles.Load(folder)!;
            var page = Encoding.UTF8.GetString(files.Response("/?x=1"));
            Assert.StartsWith("HTTP/1.1 200 OK\r\nContent-Type: text/html", page);
            Assert.EndsWith("\r\n\r\n<p>deck</p>", page);
            Assert.StartsWith("HTTP/1.1 404", Encoding.UTF8.GetString(files.Response("/../secret")));
        }
        finally
        {
            Directory.Delete(folder, true);
        }
    }

    [Fact]
    public void TheCodeCarriesTheKeyInTheFragment()
    {
        var invitation = new WebDeckInvitation("dp-0212345678ab", 47800, [.. Enumerable.Repeat((byte)0xFB, 32)]);
        Assert.StartsWith("http://pc.local:47800/#dp-0212345678ab.-_v7", invitation.Url("pc.local"));
        Assert.DoesNotContain("=", invitation.Url("pc.local"));
        Assert.DoesNotContain("47800", invitation.ToString());
        Assert.Matches("^dp-02[0-9a-f]{10}$", WebDeckInvitation.NewDeviceId());
    }

    [Fact]
    public void HotkeysTextAndMediaKeysBecomeKeyStrokes()
    {
        // Ctrl+Shift+Left: pressed in order, released backwards; the arrow is an extended key.
        var hotkey = KeyStrokes.For(new HidAction { Hotkey = new Hotkey { Modifiers = 3, Keycodes = { 0x50 } } });
        Assert.Equal([0x1D, 0x2A, 0x4B, 0x4B, 0x2A, 0x1D], Assert.Single(hotkey).Select(k => (int)k.Scan));
        Assert.Equal([false, false, false, true, true, true], hotkey[0].Select(k => k.Up));
        Assert.True(hotkey[0][2].Extended);
        var text = KeyStrokes.For(new HidAction { Text = "ü\r\n" });
        Assert.Equal((true, 'ü'), (text[0][0].Unicode, (char)text[0][0].Scan));
        Assert.Equal(0x1C, text[1][0].Scan);
        Assert.Equal(0xB3, KeyStrokes.For(new HidAction { Media = MediaKey.PlayPause })[0][0].VirtualKey);
        Assert.Throws<NotSupportedException>(() => KeyStrokes.For(new HidAction { Hotkey = new Hotkey { Keycodes = { 0x48 } } }));
    }

    [Fact]
    public void ThePagesSentToADeckAreRememberedFromTheCommitOn()
    {
        var memory = new TileMemory();
        memory.Remember("a", new Envelope { LayoutBegin = new LayoutBegin() });
        memory.Remember("a", new Envelope { LayoutPage = new LayoutPage { Page = new Page { PageId = "home" } } });
        Assert.Null(memory.SentPage("a", "home"));
        memory.Remember("a", new Envelope { LayoutCommit = new LayoutCommit() });
        Assert.NotNull(memory.SentPage("a", "home"));
        memory.Forget("a");
        Assert.Null(memory.SentPage("a", "home"));
    }
}
