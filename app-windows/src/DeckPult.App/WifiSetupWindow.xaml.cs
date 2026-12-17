using System;
using System.Collections.Generic;
using System.Windows;
using DeckPult.Core;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;
using DeckPult.Protocol;

namespace DeckPult.App;

/// <summary>
/// Wi-Fi set-up for one deck connected by USB (LINK.md, "Set-up"). The user types network name and password; the app
/// never reads passwords saved in Windows. The password goes into one WifiConfig message and is neither stored nor
/// logged. WifiStatus from the deck is shown as it arrives.
/// </summary>
public partial class WifiSetupWindow : Window
{
    private readonly Strings _strings;
    private readonly WifiSetup _setup;
    private readonly DeckRegistry _registry;
    private readonly string _deviceId;
    private bool _busy;

    public WifiSetupWindow(Strings strings, WifiSetup setup, DeckRegistry registry, string deviceId, string name)
    {
        _strings = strings;
        _setup = setup;
        _registry = registry;
        _deviceId = deviceId;
        InitializeComponent();

        Title = strings.Get("wifi.title", new Dictionary<string, string> { ["name"] = name });
        ExplainText.Text = strings["wifi.explain"];
        NetworkLabel.Content = strings["wifi.network"];
        PasswordLabel.Content = strings["wifi.password"];
        ConnectButton.Content = strings["wifi.connect"];
        TurnOffButton.Content = strings["wifi.turn_off"];
        CancelButton.Content = strings["common.cancel"];

        _registry.MessageReceived += OnMessage;
        _registry.Changed += OnRegistryChanged;
        Closed += (_, _) =>
        {
            _registry.MessageReceived -= OnMessage;
            _registry.Changed -= OnRegistryChanged;
            PasswordInput.Clear();
        };
        NetworkBox.TextChanged += (_, _) => UpdateButtons();
        PasswordInput.PasswordChanged += (_, _) => UpdateButtons();
        UpdateButtons();
        NetworkBox.Focus();
    }

    private void OnMessage(DeckMessage message)
    {
        // Raised on a link thread.
        if (message.DeviceId != _deviceId || message.Envelope.BodyCase != Envelope.BodyOneofCase.WifiStatus) return;
        var state = message.Envelope.WifiStatus.State;
        Dispatcher.InvokeAsync(() => StatusText.Text = _strings[WifiSetup.StateKey(state)]);
    }

    private void OnRegistryChanged() => Dispatcher.InvokeAsync(UpdateButtons);

    private void UpdateButtons()
    {
        var cable = _registry.Find(_deviceId) is { } deck && WifiSetup.CanSetUp(deck);
        // Invalid input (network name 1–32 bytes, password up to 64 bytes) disables Connect instead of an error text.
        ConnectButton.IsEnabled = cable && !_busy && WifiSetup.IsValid(NetworkBox.Text, PasswordInput.Password);
        TurnOffButton.IsEnabled = cable && !_busy;
        NetworkBox.IsEnabled = cable && !_busy;
        PasswordInput.IsEnabled = cable && !_busy;
        var needsCable = _strings["wifi.needs_cable"];
        if (!cable) StatusText.Text = needsCable;
        else if (StatusText.Text == needsCable) StatusText.Text = "";
    }

    private async void OnConnect(object sender, RoutedEventArgs e)
    {
        var ssid = NetworkBox.Text;
        var password = PasswordInput.Password;
        if (!WifiSetup.IsValid(ssid, password)) return; // Connect is disabled then; Enter must not bypass it
        PasswordInput.Clear();
        await RunAsync(() => _setup.ConnectAsync(_deviceId, ssid, password), "wifi.state.connecting");
    }

    private async void OnTurnOff(object sender, RoutedEventArgs e) =>
        await RunAsync(() => _setup.TurnOffAsync(_deviceId), "wifi.state.off");

    private void OnCancel(object sender, RoutedEventArgs e) => Close();

    private async System.Threading.Tasks.Task RunAsync(Func<System.Threading.Tasks.Task<WifiSetupResult>> action, string sentKey)
    {
        _busy = true;
        UpdateButtons();
        WifiSetupResult result;
        try
        {
            result = await action();
        }
        catch (Exception ex) when (ex is System.IO.IOException or InvalidOperationException or OperationCanceledException
                                       or UnauthorizedAccessException or System.Security.Cryptography.CryptographicException)
        {
            result = WifiSetupResult.SendFailed;
        }
        _busy = false;
        if (!IsLoaded) return;
        if (result == WifiSetupResult.Sent) StatusText.Text = _strings[sentKey];
        else ShowResult(result);
        UpdateButtons();
    }

    private void ShowResult(WifiSetupResult result)
    {
        if (WifiSetup.ResultKey(result) is { } key) StatusText.Text = _strings[key];
    }
}
