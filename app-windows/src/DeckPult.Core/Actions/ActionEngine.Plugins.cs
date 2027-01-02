using DeckPult.Core.Link;
using DeckPult.Core.Plugins;
using DeckPult.Protocol;

namespace DeckPult.Core.Actions;

/// <summary>Tiles bound to plugin actions, and pages plugins keep open while they wait for the user.</summary>
public sealed partial class ActionEngine
{
    private readonly PluginHub? _plugins;
    /// <summary>The page each deck shows, as far as this computer knows: swipes and folders are not reported.</summary>
    private readonly Dictionary<string, string> _lastKnownPage = new(StringComparer.Ordinal);
    private readonly Dictionary<string, (object Connection, string PageId)> _heldPages = new(StringComparer.Ordinal);
    /// <summary>Decks whose plugin tiles were told about.</summary>
    private HashSet<string> _connected = new(StringComparer.Ordinal);

    private void ConnectPlugins()
    {
        if (_plugins is null) return;
        _plugins.Registered += AllPluginTilesAppear;
        _plugins.HoldPage += OnHoldPage;
        _links.Changed += OnLinksChanged;
    }

    private void DisconnectPlugins()
    {
        if (_plugins is null) return;
        _plugins.Registered -= AllPluginTilesAppear;
        _plugins.HoldPage -= OnHoldPage;
        _links.Changed -= OnLinksChanged;
    }

    private void OnLinksChanged()
    {
        var now = _links.Decks.Select(d => d.DeviceId).ToHashSet(StringComparer.Ordinal);
        List<(string DeviceId, HostActionsConfig Config)> gone;
        lock (_gate)
        {
            gone = _connected.Where(d => !now.Contains(d) && _configs.ContainsKey(d)).Select(d => (d, _configs[d])).ToList();
            _connected = now;
        }
        foreach (var (deviceId, config) in gone) TellPluginTiles("willDisappear", deviceId, config);
    }

    private void AllPluginTilesAppear()
    {
        foreach (var deck in _links.Decks) PluginTilesAppear(deck.DeviceId);
    }

    private void PluginTilesAppear(string deviceId)
    {
        if (_plugins is null || _links.Find(deviceId) is not { VersionMismatch: false }) return;
        TellPluginTiles("willAppear", deviceId, GetConfig(deviceId));
    }

    /// <summary>Tells plugins about the deck's tiles bound to them; with <paramref name="except"/> not those that stay the same there.</summary>
    private void TellPluginTiles(string name, string deviceId, HostActionsConfig config, HostActionsConfig? except = null)
    {
        if (_plugins is null) return;
        foreach (var (binding, action) in config.Bindings)
        {
            if (action.Kind != "plugin") continue;
            if (except is not null && except.Bindings.TryGetValue(binding, out var next)
                && next.ToJson().ToJsonString() == action.ToJson().ToJsonString()) continue;
            var slash = binding.IndexOf('/');
            _plugins.DispatchKey(name, deviceId, binding[..slash], binding[(slash + 1)..], action);
        }
    }

    // ---- pages ----

    /// <summary>Pages on which an agent's question opens by itself: those with a Confirm tile, and Claude's app rule.</summary>
    public IReadOnlyList<string> QuestionPages(string deviceId)
    {
        var config = GetConfig(deviceId);
        var confirm = config.Bindings.Where(b => b.Value.Kind == "plugin"
                && b.Value.ToJson()["pluginId"]?.ToString() == "claude-code" && b.Value.ToJson()["actionId"]?.ToString() == "confirm")
            .Select(b => b.Key[..b.Key.IndexOf('/')]);
        var rules = config.AppRules.Where(r => r.Enabled && r.Matches("claude.exe", "Claude")).Select(r => r.PageId);
        return confirm.Concat(rules).Distinct().Order(StringComparer.Ordinal).ToList();
    }

    /// <summary>A key press tells which page the deck shows.</summary>
    private void NotePage(string deviceId, string pageId)
    {
        lock (_gate)
        {
            if (!_heldPages.TryGetValue(deviceId, out var held) || held.PageId != pageId) _lastKnownPage[deviceId] = pageId;
        }
    }

    /// <summary>
    /// Opens a plugin's page and keeps app rules from switching away. Afterwards the deck goes back to the page known
    /// last; without one it stays.
    /// </summary>
    private void OnHoldPage(object connection, string? deviceId, string? pageId)
    {
        lock (_gate)
        {
            if (deviceId is null)
            {
                foreach (var deck in _heldPages.Where(h => ReferenceEquals(h.Value.Connection, connection)).Select(h => h.Key).ToList()) LetGo(deck);
            }
            else if (pageId is not null)
            {
                if (_heldPages.TryGetValue(deviceId, out var held) && held.PageId == pageId) return;
                _heldPages[deviceId] = (connection, pageId);
                _ = SendActivePageAsync(deviceId, pageId);
            }
            else if (_heldPages.TryGetValue(deviceId, out var held) && ReferenceEquals(held.Connection, connection))
            {
                LetGo(deviceId);
            }
        }
    }

    /// <summary>Call with the lock held.</summary>
    private void LetGo(string deviceId)
    {
        _heldPages.Remove(deviceId, out var held);
        if (_lastKnownPage.TryGetValue(deviceId, out var back) && back != held.PageId) _ = SendActivePageAsync(deviceId, back);
    }

    /// <summary>Shows a page on the deck, as a key with "go to page" would. The deck does not report its page back.</summary>
    public Task ShowPageAsync(string deviceId, string pageId) => SwitchPageAsync(deviceId, pageId);

    private Task SwitchPageAsync(string deviceId, string pageId)
    {
        // Sent under the lock: it is queued before this returns, so the deck ends on the page noted last.
        lock (_gate)
        {
            _lastKnownPage[deviceId] = pageId;
            // Opened once the plugin lets go.
            return _heldPages.ContainsKey(deviceId) ? Task.CompletedTask : SendActivePageAsync(deviceId, pageId);
        }
    }

    private Task<SentMessage> SendActivePageAsync(string deviceId, string pageId) =>
        _links.SendTrackedAsync(deviceId, new Envelope { ActivePage = new ActivePage { PageId = pageId } });
}
