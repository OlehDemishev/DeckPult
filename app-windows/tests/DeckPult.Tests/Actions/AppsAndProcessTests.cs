using System.Diagnostics;
using System.Text;
using DeckPult.Core.Actions;
using Xunit;

namespace DeckPult.Tests.Actions;

public sealed class AppsAndProcessTests : IDisposable
{
    private readonly string _root = Path.Combine(Path.GetTempPath(), $"dp-apps-{Guid.NewGuid():N}");
    private readonly string _installed;
    private readonly string _menu;
    private readonly string _downloads;

    public AppsAndProcessTests()
    {
        _installed = Directory.CreateDirectory(Path.Combine(_root, "Program Files")).FullName;
        _menu = Directory.CreateDirectory(Path.Combine(_root, "Start Menu")).FullName;
        _downloads = Directory.CreateDirectory(Path.Combine(_root, "Downloads")).FullName;
    }

    public void Dispose() => Directory.Delete(_root, true);

    private static string Touch(string folder, params string[] parts)
    {
        var path = Path.Combine([folder, .. parts]);
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllText(path, "");
        return path;
    }

    [Fact]
    public void StartMenuListsApplicationsOnce()
    {
        var claude = Touch(_menu, "Claude.lnk");
        var code = Touch(_menu, "Microsoft", "Visual Studio Code.lnk");
        Touch(_menu, "Microsoft", "Uninstall Code.lnk");
        Touch(_menu, "Tool", "Manual.lnk");
        Touch(_menu, "Tool", "unins000.lnk");
        var store = Touch(_menu, "Store App.lnk");
        Touch(_menu, "readme.txt");
        var common = Directory.CreateDirectory(Path.Combine(_root, "Common")).FullName;
        Touch(common, "claude.lnk"); // the user's own shortcut wins

        var targets = new Dictionary<string, string?>
        {
            ["Claude"] = @"C:\Users\me\AppData\Local\AnthropicClaude\claude.exe",
            ["Visual Studio Code"] = @"C:\Program Files\Microsoft VS Code\Code.exe",
            ["Uninstall Code"] = @"C:\Program Files\Microsoft VS Code\helper.exe",
            ["Manual"] = @"C:\Program Files\Tool\manual.pdf",
            ["unins000"] = @"C:\Program Files\Tool\unins000.exe",
            ["Store App"] = null,
        };
        var apps = StartMenuApps.List([_menu, common, Path.Combine(_root, "missing")],
            shortcut => targets[Path.GetFileNameWithoutExtension(shortcut)]);

        Assert.Equal(
            [new InstalledAppInfo("Claude", "claude", claude), new InstalledAppInfo("Store App", "", store),
             new InstalledAppInfo("Visual Studio Code", "Code", code)],
            apps);
        // A shortcut that cannot be read is still offered, by its name.
        Assert.Equal("", StartMenuApps.List([_menu], _ => throw new InvalidOperationException()).First(a => a.Name == "Claude").BundleId);
    }

    [Fact]
    public void ApplicationsAreFoundByPathIdOrNameAndJudgedByTheirFolder()
    {
        var exe = Touch(_installed, "Tool", "tool.exe");
        var shortcut = Touch(_menu, "Tool.lnk");
        var download = Touch(_downloads, "setup.exe");
        var elsewhereShortcut = Touch(_downloads, "Odd.lnk");
        Touch(_installed, "Tool", "notes.txt");
        IReadOnlyList<InstalledAppInfo> apps = [new("Tool", "tool", shortcut), new("Odd", "", elsewhereShortcut)];
        var locator = new AppLocator([_installed, _menu + Path.DirectorySeparatorChar, ""], () => apps);

        Assert.Equal(new AppLocator.Installed(exe), locator.Locate(exe));
        Assert.Equal(new AppLocator.Installed(shortcut), locator.Locate(" TOOL "));
        Assert.Equal(new AppLocator.Installed(shortcut), locator.Locate("tool.exe"));
        Assert.Equal(new AppLocator.Elsewhere(download), locator.Locate(download));
        Assert.Equal(new AppLocator.Elsewhere(elsewhereShortcut), locator.Locate("Odd"));
        // "Program Files/../Downloads/setup.exe" counts as what it is.
        Assert.Equal(new AppLocator.Elsewhere(download), locator.Locate(Path.Combine(_installed, "..", "Downloads", "setup.exe")));
        // A folder that only starts like an installed one is not one.
        var lookalike = Touch(_root, "Program Files Evil", "x.exe");
        Assert.Equal(new AppLocator.Elsewhere(lookalike), locator.Locate(lookalike));

        foreach (var missing in new[] { "", "  ", "Unknown", "../Downloads/setup", @"..\Downloads\setup", "c:setup",
                     Path.Combine(_installed, "Tool", "notes.txt"), Path.Combine(_installed, "Tool"), Path.Combine(_installed, "gone.exe"), "To\0ol" })
            Assert.IsType<AppLocator.Missing>(locator.Locate(missing));
    }

    [Fact]
    public void AppApprovalHasItsOwnHash()
    {
        // The same value as the Mac app computes: SHA-256 of "deckpult-open-app\n" and the trimmed text.
        Assert.Equal("136d7c860656bc97f043adbdc1985129b056fe35ad38dd165029b1d95aa0c402", CommandAllowlist.ComputeAppHash(" /tmp/Tool.exe\n"));
        Assert.Null(CommandAllowlist.ComputeAppHash(" "));
        Assert.Null(CommandAllowlist.ComputeAppHash("a\0b"));
        var list = new CommandAllowlist();
        list.SetAppApproved("deckpult-open-app", true);
        Assert.True(list.IsAppApproved("deckpult-open-app"));
        Assert.False(list.IsApproved("deckpult-open-app"));
        list.Approve("x.exe");
        Assert.False(list.IsAppApproved("x.exe"));
    }

    [Fact]
    public void CommandsGoToCmdUnchanged()
    {
        var info = ProcessRunner.ForCmd("echo \"a b\" & dir", @"C:\work", @"C:\Windows\System32\cmd.exe");
        Assert.Equal(@"C:\Windows\System32\cmd.exe", info.FileName);
        Assert.Equal("/d /s /c \"echo \"a b\" & dir\"", info.Arguments);
        Assert.Equal(@"C:\work", info.WorkingDirectory);
        Assert.Equal("", ProcessRunner.ForCmd("x", null).WorkingDirectory);
        var output = ProcessRunner.ForCmdOutput("echo \"a&b\"", @"C:\work");
        Assert.DoesNotContain("a&b", output.Arguments); // the outer cmd would cut it
        Assert.Equal("echo \"a&b\"", output.Environment["DECKPULT_COMMAND"]);
        Assert.Equal(@"C:\work", output.WorkingDirectory);
    }

    private static ProcessStartInfo Sh(string script)
    {
        var info = new ProcessStartInfo("/bin/sh");
        info.ArgumentList.Add("-c");
        info.ArgumentList.Add(script);
        return info;
    }

    [Fact]
    public async Task ProgramsRunToTheirEndWithinTheirTime()
    {
        if (OperatingSystem.IsWindows()) return; // the scripts below are for /bin/sh
        var marker = Path.Combine(_root, "ran");
        var info = Sh("cat; yes | head -c 300000; pwd > ran; exit 3"); // reads the empty input, prints more than a pipe holds
        info.WorkingDirectory = _root;
        Assert.Equal(3, await ProcessRunner.RunAsync(info, TimeSpan.FromSeconds(20)));
        Assert.True(File.Exists(marker));

        var started = Stopwatch.StartNew();
        await Assert.ThrowsAsync<TimeoutException>(() => ProcessRunner.RunAsync(Sh("sleep 30"), TimeSpan.FromMilliseconds(300)));
        Assert.True(started.Elapsed < TimeSpan.FromSeconds(10));

        await Assert.ThrowsAsync<InvalidOperationException>(() => ProcessRunner.RunAsync(new ProcessStartInfo(Path.Combine(_root, "none")), TimeSpan.FromSeconds(5)));
        var noFolder = Sh("true");
        noFolder.WorkingDirectory = Path.Combine(_root, "none");
        await Assert.ThrowsAsync<InvalidOperationException>(() => ProcessRunner.RunAsync(noFolder, TimeSpan.FromSeconds(5)));
        using var cancelled = new CancellationTokenSource(200);
        await Assert.ThrowsAnyAsync<OperationCanceledException>(() => ProcessRunner.RunAsync(Sh("sleep 30"), TimeSpan.FromSeconds(20), cancelled.Token));
    }

    [Fact]
    public async Task OutputIsReadWithinLimits()
    {
        if (OperatingSystem.IsWindows()) return; // the scripts below are for /bin/sh
        var limit = TimeSpan.FromSeconds(20);
        var (code, output) = await ProcessRunner.RunForOutputAsync(Sh("echo hello; exit 4"), limit);
        Assert.Equal((4, "hello\n"), (code, Encoding.UTF8.GetString(output)));

        // More than a pipe holds: the program still ends, and the start is kept.
        (code, output) = await ProcessRunner.RunForOutputAsync(Sh("yes | head -c 300000"), limit);
        Assert.Equal((0, ProcessRunner.MaxOutputBytes), (code, output.Length));

        // A child left behind keeps the output open; the answer comes when the program itself ends.
        var started = Stopwatch.StartNew();
        (_, output) = await ProcessRunner.RunForOutputAsync(Sh("echo first; sleep 8 & exit 0"), limit);
        Assert.Equal("first\n", Encoding.UTF8.GetString(output));
        Assert.True(started.Elapsed < TimeSpan.FromSeconds(6));

        await Assert.ThrowsAsync<TimeoutException>(() => ProcessRunner.RunForOutputAsync(Sh("yes"), TimeSpan.FromMilliseconds(300)));
    }

    [Fact]
    public void OutputIsUtf8OrInTheConsolesCodePage()
    {
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
        var german = Encoding.GetEncoding(850);
        Assert.Equal("Müller", ProcessRunner.Decode(Encoding.UTF8.GetBytes("Müller"), german));
        Assert.Equal("Müller", ProcessRunner.Decode(german.GetBytes("Müller"), german));
        Assert.Equal("Привіт", ProcessRunner.Decode(Encoding.GetEncoding(1251).GetBytes("Привіт"), Encoding.GetEncoding(1251)));
        // Cut inside a letter by the size limit: still UTF-8.
        var cut = Encoding.UTF8.GetBytes(new string('a', ProcessRunner.MaxOutputBytes - 1) + "ü")[..ProcessRunner.MaxOutputBytes];
        Assert.Equal(new string('a', ProcessRunner.MaxOutputBytes - 1), ProcessRunner.Decode(cut, german));
    }
}
