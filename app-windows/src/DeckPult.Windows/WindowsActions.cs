using DeckPult.Protocol;
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using DeckPult.Core.Actions;
using DeckPult.Core.Link;

namespace DeckPult.Windows;

/// <summary>
/// Carries out host actions on Windows. The deck only ever sends ids; what they open or run is stored on this computer
/// (Golden Rule 6), and <see cref="ActionEngine"/> has checked the approvals before it calls here.
/// </summary>
public sealed class WindowsActions : IHostActionExecutor
{
    private static readonly TimeSpan AppListAge = TimeSpan.FromSeconds(30);

    private readonly ILinkLog _log;
    private readonly AppLocator _locator;
    private readonly object _gate = new();
    private IReadOnlyList<InstalledAppInfo> _apps = [];
    private long _appsReadAt = long.MinValue;
    private readonly WindowsVolume _volume;
    private readonly WindowsMedia _media;
    private readonly CpuMeter _cpu = new(WindowsLoad.ReadCpuTimes, TimeProvider.System);

    /// <summary>For decks that are no keyboards. Windows drops the input for an elevated window: nothing to be done.</summary>
    public async Task PressAsync(HidAction action)
    {
        foreach (var group in KeyStrokes.For(action))
        {
            var inputs = group.Select(ToInput).ToArray();
            if (SendInput((uint)inputs.Length, inputs, Marshal.SizeOf<Input>()) != inputs.Length)
                throw new InvalidOperationException("Windows refused the key press");
            // Long enough for programs that look at the keyboard now and then (games, remote desktops).
            await Task.Delay(8).ConfigureAwait(false);
        }
    }

    private static Input ToInput(KeyStroke key) => new()
    {
        Type = 1, // INPUT_KEYBOARD
        Keyboard = new KeyboardInput
        {
            VirtualKey = key.VirtualKey,
            Scan = key.Scan,
            Flags = (key.Extended ? 0x1u : 0) | (key.Up ? 0x2u : 0) | (key.Unicode ? 0x4u : key.VirtualKey == 0 ? 0x8u : 0),
        },
    };

    [StructLayout(LayoutKind.Sequential)]
    private struct KeyboardInput
    {
        public ushort VirtualKey, Scan;
        public uint Flags, Time;
        public IntPtr ExtraInfo;
        // INPUT is as big as its largest member, the mouse one: eight bytes more than this.
        private readonly uint _pad1, _pad2;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Input
    {
        public uint Type;
        public KeyboardInput Keyboard;
    }

    [DllImport("user32.dll", SetLastError = true)]
    private static extern uint SendInput(uint count, Input[] inputs, int size);

    public WindowsActions(ILinkLog log)
    {
        _log = log;
        _volume = new WindowsVolume(log);
        _media = new WindowsMedia(log);
        _locator = new AppLocator(InstalledFolders(), ListApps);
    }

    /// <summary>The "Programs" folders of the Start menu, the user's first.</summary>
    private static string[] StartMenuFolders() =>
    [
        Environment.GetFolderPath(Environment.SpecialFolder.Programs),
        Environment.GetFolderPath(Environment.SpecialFolder.CommonPrograms),
    ];

    /// <summary>Folders whose applications open without approval.</summary>
    private static IEnumerable<string> InstalledFolders()
    {
        var local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        return
        [
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
            Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),
            Environment.GetFolderPath(Environment.SpecialFolder.Windows),
            local.Length > 0 ? Path.Combine(local, "Programs") : "",
            local.Length > 0 ? Path.Combine(local, "Microsoft", "WindowsApps") : "",
            .. StartMenuFolders(),
        ];
    }

    /// <summary>The Start menu's applications, read again at most every 30 seconds.</summary>
    public IReadOnlyList<InstalledAppInfo> ListApps()
    {
        lock (_gate)
        {
            var now = Environment.TickCount64;
            if (_appsReadAt != long.MinValue && now - _appsReadAt < (long)AppListAge.TotalMilliseconds) return _apps;
            // The shell's shortcut object wants a single-threaded apartment; callers come from any thread.
            IReadOnlyList<InstalledAppInfo> apps = [];
            var thread = new Thread(() =>
            {
                try
                {
                    apps = StartMenuApps.List(StartMenuFolders().Where(f => f.Length > 0), ShortcutTarget.Read);
                }
                catch (Exception ex)
                {
                    _log.Write(LogLevel.Warning, $"cannot list applications ({ex.GetType().Name})");
                }
            }) { IsBackground = true, Name = "DeckPult app list" };
            thread.SetApartmentState(ApartmentState.STA);
            thread.Start();
            thread.Join();
            _apps = apps;
            _appsReadAt = now;
            return apps;
        }
    }

    public bool AppNeedsApproval(string app) => _locator.Locate(app) is AppLocator.Elsewhere;

    public Task OpenAppAsync(string app, CancellationToken ct = default)
    {
        var path = _locator.Locate(app) switch
        {
            AppLocator.Installed found => found.Path,
            AppLocator.Elsewhere found => found.Path,
            _ => throw new FileNotFoundException("application not found"),
        };
        Start(path);
        return Task.CompletedTask;
    }

    public Task OpenUrlAsync(Uri url, CancellationToken ct = default)
    {
        // The engine refused file: and script schemes. A one-letter scheme would be a drive.
        if (!url.IsAbsoluteUri || url.Scheme.Length < 2 || url.IsFile) throw new ArgumentException("not a link", nameof(url));
        Start(url.AbsoluteUri);
        return Task.CompletedTask;
    }

    public async Task RunShellAsync(string command, string? workingDir, CancellationToken ct = default)
    {
        var comspec = Path.Combine(Environment.SystemDirectory, "cmd.exe");
        try
        {
            var code = await ProcessRunner.RunAsync(ProcessRunner.ForCmd(command, workingDir, comspec), ProcessRunner.ActionTimeout, ct)
                .ConfigureAwait(false);
            if (code != 0) _log.Write(LogLevel.Info, $"command of a key ended with code {code}");
        }
        catch (TimeoutException)
        {
            _log.Write(LogLevel.Warning, "command of a key ended after its time limit");
            throw;
        }
    }

    public async Task<string> RunShellOutputAsync(string command, string? workingDir, CancellationToken ct = default)
    {
        var comspec = Path.Combine(Environment.SystemDirectory, "cmd.exe");
        var (code, output) = await ProcessRunner
            .RunForOutputAsync(ProcessRunner.ForCmdOutput(command, workingDir, comspec), ProcessRunner.ReadTimeout, ct)
            .ConfigureAwait(false);
        if (code != 0) throw new InvalidOperationException($"exit code {code}");
        return ProcessRunner.Decode(output, WindowsLoad.ConsoleEncoding);
    }

    public VolumeLevel? ReadVolume() => _volume.Read();

    public VolumeLevel? ChangeVolume(int percentPoints) => _volume.Change(percentPoints);

    public VolumeLevel? ToggleMute() => _volume.ToggleMute();

    public double? ReadLoad(string source) => source switch
    {
        "cpu" => _cpu.Read(),
        "memory" => WindowsLoad.ReadMemory(),
        _ => null,
    };

    public IReadOnlyDictionary<string, PlayerState> ReadPlayers() => _media.Read();

    public void LockScreen()
    {
        if (!NativeMethods.LockWorkStation()) throw new InvalidOperationException($"cannot lock (error {Marshal.GetLastWin32Error()})");
    }

    /// <summary>Opens a file or link the way a double click does.</summary>
    private static void Start(string target)
    {
        try
        {
            using var process = Process.Start(new ProcessStartInfo(target) { UseShellExecute = true });
        }
        catch (Win32Exception ex)
        {
            throw new InvalidOperationException($"cannot open: {ex.Message}", ex);
        }
    }
}
