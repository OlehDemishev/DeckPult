using DeckPult.Core;

namespace DeckPult.Tests;

public sealed class UpdateAndPreferencesTests
{
    private static Task<UpdateResult> Check(string body, int status = 200) =>
        UpdateCheck.CheckAsync("0.1.0", _ => Task.FromResult((body, status)));

    private static string Release(string tag, string file) =>
        "{\"tag_name\":\"" + tag + "\",\"assets\":[{\"name\":\"" + file + "\"}]}";

    [Fact]
    public async Task ANewerReleaseWithAWindowsFileIsOffered()
    {
        var result = await Check(Release("v0.2.0", "DeckPult-0.2.0-win-x64.zip"));
        Assert.Equal((UpdateState.Available, "0.2.0"), (result.State, result.Version));
        Assert.Equal("https://github.com/OlehDemishev/DeckPult/releases/tag/v0.2.0", result.Page!.ToString());
        // A release for other systems only is nothing new here.
        Assert.Equal(UpdateState.UpToDate, (await Check(Release("v0.2.0", "DeckPult-0.2.0-mac-arm64.dmg"))).State);
        Assert.Equal(UpdateState.UpToDate, (await Check(Release("v0.1.0", "DeckPult-0.1.0-win-x64.zip"))).State);
    }

    [Fact]
    public async Task OtherAnswersAreSaidAsTheyAre()
    {
        Assert.Equal(UpdateState.NoRelease, (await Check("", 404)).State);
        Assert.Equal(UpdateState.Failed, (await Check("", 500)).State);
        Assert.Equal(UpdateState.Failed, (await Check("<html>")).State);
        Assert.Equal(UpdateState.Failed, (await Check("{}")).State);
        Assert.Equal(UpdateState.Failed, (await Check(Release("../x", "a-win-x64.zip"))).State);
        Assert.True(UpdateCheck.IsNewer("1.0", "1.0-beta"));
        Assert.False(UpdateCheck.IsNewer("1.0-beta", "1.0"));
    }

    [Fact]
    public void PreferencesAreKeptAndADamagedFileMeansTheDefaults()
    {
        var root = Directory.CreateTempSubdirectory("deckpult-preferences").FullName;
        try
        {
            Assert.Equal("", AppPreferences.Load(root).Language);
            new AppPreferences("uk").Save(root);
            Assert.Equal("uk", AppPreferences.Load(root).Language);
            File.WriteAllText(Path.Combine(root, "preferences.json"), "{\"language\":\"xx\"}");
            Assert.Equal("", AppPreferences.Load(root).Language);
            File.WriteAllText(Path.Combine(root, "preferences.json"), "{");
            Assert.Equal("", AppPreferences.Load(root).Language);
        }
        finally
        {
            Directory.Delete(root, recursive: true);
        }
    }
}
