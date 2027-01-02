using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Threading;
using DeckPult.Core;
using DeckPult.Core.Actions;
using DeckPult.Core.Display;
using DeckPult.Core.Editor;
using DeckPult.Core.Layouts;
using DeckPult.Core.Link;
using DeckPult.Core.Plugins;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.Wpf;

namespace DeckPult.App;

/// <summary>
/// The layout editor (docs/EDITOR.md, "App side"): the bundled editor files under
/// <c>https://editor.deckpult.invalid/</c> in a WebView2, talking to the app only through <see cref="EditorBridge"/>.
/// Messages are accepted only from that origin's main frame; every other navigation, new windows, downloads and
/// permission requests are refused, and requests to any other host are answered 403 (no network). Developer tools,
/// the context menu and browser keys exist in debug builds only; so does <c>DECKPULT_EDITOR_URL</c>.
/// A missing WebView2 runtime or missing editor files give a message in the window instead of a crash.
/// </summary>
public partial class EditorWindow : Window
{
    /// <summary>After the user closes the window it stays alive (hidden) this long, so the editor's last save
    /// (half a second after the last change) still arrives (docs/EDITOR.md, "Saving").</summary>
    private static readonly TimeSpan CloseDelay = TimeSpan.FromSeconds(2);

    private readonly Strings _strings;
    private readonly ILinkLog _log;
    private readonly string _userDataFolder;
    private readonly EditorOrigin _origin;
    private readonly EditorBridge _bridge;
    private WebView2? _webView;
    private CoreWebView2? _core;
    private DispatcherTimer? _closeTimer;
    private bool _closing;

    public EditorWindow(Strings strings, LayoutSync sync, AppInfo info, string userDataFolder, ILinkLog log,
        ActionEngine? actions = null, Func<IReadOnlyList<InstalledAppInfo>>? listApps = null, PluginHub? plugins = null,
        DeckDisplayService? display = null, TileMemory? tiles = null)
    {
        _strings = strings;
        _log = log;
        _userDataFolder = userDataFolder;
        InitializeComponent();
        Title = strings["shell.editor.title"];
        _origin = ChooseOrigin(log);
        _bridge = new EditorBridge(sync, info, PostFromAnyThread, log, actions, listApps, plugins, display, tiles);
        Loaded += OnLoaded;
        Closing += OnClosing;
        Closed += OnClosed;
    }

    private static bool IsDebugBuild
    {
        get
        {
#if DEBUG
            return true;
#else
            return false;
#endif
        }
    }

    /// <summary>Shows the window (again) with the deck chosen in the menu, if any.</summary>
    public void OpenSmartHome() => _bridge.OpenSmartHome();

    public void OpenPresets() => _bridge.OpenPresets();

    public void ShowFor(string? deviceId)
    {
        _closeTimer?.Stop();
        if (deviceId is not null) _bridge.SelectDevice(deviceId);
        if (!IsVisible) Show();
        if (WindowState == WindowState.Minimized) WindowState = WindowState.Normal;
        Activate();
    }

    private static EditorOrigin ChooseOrigin(ILinkLog log)
    {
#if DEBUG
        var value = Environment.GetEnvironmentVariable(EditorOrigin.DevUrlVariable);
        if (!string.IsNullOrEmpty(value))
        {
            if (EditorOrigin.FromDevUrl(value) is { } dev)
            {
                log.Write(LogLevel.Info, $"editor: loading from {dev.Origin} ({EditorOrigin.DevUrlVariable})");
                return dev;
            }
            log.Write(LogLevel.Warning, $"editor: {EditorOrigin.DevUrlVariable} ignored (only http://localhost:<port> or http://127.0.0.1:<port>)");
        }
#endif
        return EditorOrigin.Bundled;
    }

    private async void OnLoaded(object sender, RoutedEventArgs e)
    {
        try
        {
            await InitializeWebViewAsync();
        }
        catch (Exception ex) when (ex is ObjectDisposedException or TaskCanceledException)
        {
            // Closed while starting.
        }
    }

    private async Task InitializeWebViewAsync()
    {
        if (_webView is not null || MessageText.Visibility == Visibility.Visible) return;
        var folder = Path.Combine(AppContext.BaseDirectory, "editor");
        if (!_origin.IsDevServer && !File.Exists(Path.Combine(folder, "index.html")))
        {
            _log.Write(LogLevel.Warning, "editor: editor files are missing from this build");
            ShowMessage("shell.editor.missing");
            return;
        }
        try
        {
            Directory.CreateDirectory(_userDataFolder);
            var environment = await CoreWebView2Environment.CreateAsync(null, _userDataFolder);
            if (_closing) return;
            var webView = new WebView2 { DefaultBackgroundColor = System.Drawing.Color.White };
            _webView = webView;
            Host.Children.Add(webView);
            await webView.EnsureCoreWebView2Async(environment);
            if (_closing) return;
            Configure(webView.CoreWebView2, environment, folder);
        }
        catch (WebView2RuntimeNotFoundException)
        {
            _log.Write(LogLevel.Warning, "editor: WebView2 runtime not installed");
            ShowMessage("shell.editor.webview_missing");
        }
        catch (Exception ex) when (ex is COMException or InvalidOperationException or UnauthorizedAccessException
                                       or IOException or ArgumentException or NotSupportedException)
        {
            _log.Write(LogLevel.Error, $"editor: web view could not start ({ex.GetType().Name})");
            ShowMessage("shell.editor.failed");
        }
    }

    private void Configure(CoreWebView2 core, CoreWebView2Environment environment, string folder)
    {
        var settings = core.Settings;
        settings.AreDevToolsEnabled = IsDebugBuild;
        settings.AreDefaultContextMenusEnabled = IsDebugBuild;
        settings.AreBrowserAcceleratorKeysEnabled = IsDebugBuild;
        settings.IsStatusBarEnabled = false;
        settings.AreHostObjectsAllowed = false;
        settings.IsWebMessageEnabled = true;
        settings.IsPasswordAutosaveEnabled = false;
        settings.IsGeneralAutofillEnabled = false;
        settings.IsSwipeNavigationEnabled = false;
        settings.IsReputationCheckingRequired = false; // SmartScreen would send addresses to Microsoft; there are none to check

        if (!_origin.IsDevServer)
            core.SetVirtualHostNameToFolderMapping(EditorOrigin.VirtualHostName, folder, CoreWebView2HostResourceAccessKind.Deny);

        core.NavigationStarting += (_, e) =>
        {
            if (!_origin.Contains(e.Uri))
            {
                e.Cancel = true;
                _log.Write(LogLevel.Warning, "editor: navigation away from the editor refused");
                return;
            }
            _bridge.Reset(); // a (re)loading page asks app.info first; no events until then
        };
        core.FrameNavigationStarting += (_, e) =>
        {
            if (!_origin.Contains(e.Uri)) e.Cancel = true;
        };
        core.NewWindowRequested += (_, e) => e.Handled = true; // handled without a window: nothing opens
        core.DownloadStarting += (_, e) =>
        {
            e.Cancel = true;
            e.Handled = true;
        };
        core.PermissionRequested += (_, e) =>
        {
            e.State = CoreWebView2PermissionState.Deny;
            e.Handled = true;
        };
        core.AddWebResourceRequestedFilter("*", CoreWebView2WebResourceContext.All);
        core.WebResourceRequested += (_, e) =>
        {
            // data: and blob: stay inside the page; every web address other than the editor's own is refused.
            var uri = e.Request.Uri;
            var isWeb = uri.StartsWith("http:", StringComparison.OrdinalIgnoreCase) || uri.StartsWith("https:", StringComparison.OrdinalIgnoreCase);
            if (isWeb && !_origin.Contains(uri))
                e.Response = environment.CreateWebResourceResponse(null, 403, "Forbidden", "");
        };
        core.WebMessageReceived += OnWebMessageReceived;
        core.ProcessFailed += (_, e) =>
        {
            _log.Write(LogLevel.Error, $"editor: web view process failed ({e.ProcessFailedKind})");
            if (e.ProcessFailedKind is CoreWebView2ProcessFailedKind.BrowserProcessExited) Dispatcher.InvokeAsync(() => ShowMessage("shell.editor.failed"));
        };
        _core = core;
        core.Navigate(_origin.Start.ToString());
    }

    /// <summary>Only the editor's own main frame: CoreWebView2.WebMessageReceived carries top-level messages only, and the
    /// source must be the editor's origin.</summary>
    private void OnWebMessageReceived(object? sender, CoreWebView2WebMessageReceivedEventArgs e)
    {
        if (!_origin.Contains(e.Source))
        {
            _log.Write(LogLevel.Warning, "editor: message from another origin ignored");
            return;
        }
        string text;
        try
        {
            text = e.TryGetWebMessageAsString();
        }
        catch (ArgumentException)
        {
            _log.Write(LogLevel.Warning, "editor: message that is not text ignored");
            return;
        }
        _bridge.Receive(text);
    }

    private void PostFromAnyThread(string text)
    {
        Dispatcher.InvokeAsync(() =>
        {
            var core = _core;
            if (core is null || !_origin.Contains(core.Source)) return;
            try
            {
                core.PostWebMessageAsString(text);
            }
            catch (Exception ex) when (ex is COMException or InvalidOperationException or ObjectDisposedException)
            {
                _log.Write(LogLevel.Debug, $"editor: post failed ({ex.GetType().Name})");
            }
        });
    }

    private void ShowMessage(string key)
    {
        if (_webView is { } webView)
        {
            Host.Children.Remove(webView);
            webView.Dispose();
            _webView = null;
            _core = null;
        }
        MessageText.Text = _strings[key];
        MessageText.Visibility = Visibility.Visible;
    }

    private void OnClosing(object? sender, CancelEventArgs e)
    {
        if (_closing || _core is null) return;
        // Hide first, close a moment later: the editor's pending save still reaches the app.
        e.Cancel = true;
        Hide();
        _closeTimer ??= new DispatcherTimer(CloseDelay, DispatcherPriority.Background, (_, _) =>
        {
            _closeTimer!.Stop();
            _closing = true;
            Close();
        }, Dispatcher);
        _closeTimer.Start();
    }

    private void OnClosed(object? sender, EventArgs e)
    {
        _closing = true;
        _closeTimer?.Stop();
        _bridge.Dispose();
        _core = null;
        _webView?.Dispose();
        _webView = null;
    }
}
