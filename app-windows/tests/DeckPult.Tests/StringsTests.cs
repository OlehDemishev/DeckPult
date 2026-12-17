using DeckPult.Core;

namespace DeckPult.Tests;

public class StringsTests
{
    private static readonly Dictionary<string, IReadOnlyDictionary<string, string>> Catalogs = new()
    {
        ["en"] = new Dictionary<string, string>
        {
            ["hello"] = "Hello", ["connected"] = "Connected to {host}", ["only.en"] = "English only",
        },
        ["de"] = new Dictionary<string, string> { ["hello"] = "Hallo", ["connected"] = "Verbunden mit {host}" },
        ["uk"] = new Dictionary<string, string> { ["hello"] = "Привіт" },
    };

    [Theory]
    [InlineData(new[] { "fr-FR", "uk-UA", "de" }, "uk")]
    [InlineData(new[] { "de_AT" }, "de")]
    [InlineData(new[] { "DE" }, "de")]
    [InlineData(new[] { "fr-FR", "ja" }, "en")]
    [InlineData(new string[0], "en")]
    public void PicksFirstAvailablePreferredLanguage(string[] preferred, string expected) =>
        Assert.Equal(expected, new Strings(Catalogs, preferred).Language);

    [Fact]
    public void LooksUpInChosenLanguage() => Assert.Equal("Hallo", new Strings(Catalogs, ["de-DE"])["hello"]);

    [Fact]
    public void MissingKeyFallsBackToEnglishThenKey()
    {
        var uk = new Strings(Catalogs, ["uk"]);
        Assert.Equal("English only", uk["only.en"]);
        Assert.Equal("no.such.key", uk["no.such.key"]);
    }

    [Fact]
    public void SubstitutesPlaceholders()
    {
        var de = new Strings(Catalogs, ["de"]);
        Assert.Equal("Verbunden mit Mac mini", de.Get("connected", new Dictionary<string, string> { ["host"] = "Mac mini" }));
        Assert.Equal("Verbunden mit {host}", de["connected"]);
        Assert.Equal("{b} and 2",
            Strings.Substitute("{a} and {b}", new Dictionary<string, string> { ["a"] = "{b}", ["b"] = "2" }));
        Assert.Equal("open { brace", Strings.Substitute("open { brace", new Dictionary<string, string> { ["x"] = "1" }));
    }

    [Fact]
    public void BundledCatalogsContainMenuStrings()
    {
        var bundled = Strings.BundledCatalogs();
        Assert.Subset(new HashSet<string>(bundled.Keys), new HashSet<string> { "en", "de", "uk" });
        Assert.Subset(new HashSet<string>(bundled["en"].Keys), new HashSet<string> { "app.name", "menu.no_device", "menu.quit" });
    }

    [Fact]
    public void EditorShellStringsExistInEveryLanguage()
    {
        // Used by the tray menu and the editor window; the keys are shared with the macOS app.
        string[] keys = ["shell.open_editor", "shell.edit_deck", "shell.editor_title", "shell.editor_missing", "shell.webview_missing", "shell.editor_failed"];
        foreach (var (_, table) in Strings.BundledCatalogs())
            Assert.Subset(new HashSet<string>(table.Keys), new HashSet<string>(keys));
        var title = new Strings(Strings.BundledCatalogs(), ["en"]).Get("shell.editor_title", new Dictionary<string, string> { ["app"] = "DeckPult" });
        Assert.Equal("DeckPult – layouts", title);
    }
}
