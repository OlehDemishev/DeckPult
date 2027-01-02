using System;
using System.Collections.Generic;
using System.Linq;
using System.IO;
using System.Net;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media.Imaging;
using DeckPult.Core;
using DeckPult.Core.Link;
using DeckPult.Core.Wifi;
using QRCoder;

namespace DeckPult.App;

/// <summary>
/// Makes a tablet or phone a deck of this computer (the Mac's <c>WebDeckView</c>): a QR code to open in its browser, then
/// what is next. The code holds the deck's key; it is made for this window, and closing it before anything connected ends it.
/// </summary>
internal sealed class WebDeckWindow : Window
{
    private readonly Strings _strings;
    private readonly WifiHost _wifi;
    private readonly DeckRegistry _registry;
    private readonly Func<IPAddress?> _address;
    private readonly Action<string> _openEditor;
    private readonly StackPanel _content = new() { Margin = new Thickness(24) };
    private WebDeckInvitation? _invitation;
    private bool _useAddress;
    // Stays once it was true: the device may well go to sleep while the text is being read.
    private bool _connected;
    private bool _failed;
    private bool _closed;

    /// <param name="existing">Shows the code of this web deck again; null makes a new one.</param>
    public WebDeckWindow(Strings strings, WifiHost wifi, DeckRegistry registry, Func<IPAddress?> address,
        Action<string> openEditor, string? existing)
    {
        _strings = strings;
        _wifi = wifi;
        _registry = registry;
        _address = address;
        _openEditor = openEditor;
        Title = strings["webdeck.title"];
        Width = 400;
        SizeToContent = SizeToContent.Height;
        ResizeMode = ResizeMode.CanMinimize;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        Content = _content;
        registry.Changed += OnDecks;
        Closed += (_, _) =>
        {
            _closed = true;
            registry.Changed -= OnDecks;
            // Does nothing for a deck that connected.
            if (_invitation is { } made) wifi.Withdraw(made.DeviceId);
        };
        Refresh();
        Invite(existing);
    }

    private async void Invite(string? existing)
    {
        try
        {
            var made = existing is null ? await _wifi.InviteAsync() : await _wifi.InvitationAsync(existing);
            if (made is null) _failed = true;
            // The window was closed meanwhile.
            else if (_closed) _wifi.Withdraw(made.DeviceId);
            else _invitation = made;
        }
        catch (Exception ex) when (ex is System.Net.Sockets.SocketException or ObjectDisposedException)
        {
            _failed = true;
        }
        Refresh();
    }

    private void OnDecks() => Dispatcher.InvokeAsync(() =>
    {
        if (_connected || _invitation is null || _registry.Find(_invitation.DeviceId) is null) return;
        _connected = true;
        Refresh();
    });

    private void Refresh()
    {
        _content.Children.Clear();
        if (_failed)
        {
            Add("wifi.error.listen");
            return;
        }
        if (_connected && _invitation is { } deck)
        {
            Add("webdeck.connected").FontSize = 18;
            Add("webdeck.next");
            Add("webdeck.home_screen");
            var choose = new Button { Content = _strings["webdeck.choose_pages"], Padding = new Thickness(12, 3, 12, 3), IsDefault = true };
            choose.Click += (_, _) =>
            {
                _openEditor(deck.DeviceId);
                Close();
            };
            _content.Children.Add(choose);
            return;
        }
        Add("webdeck.scan");
        if (_invitation is { } invitation)
        {
            // The name stays when the address changes; not every network passes it on.
            var host = _useAddress && _address() is { } ip ? ip.ToString() : Dns.GetHostName().ToLowerInvariant() + ".local";
            var image = new Image { Source = Code(invitation.Url(host)), Width = 240, Height = 240, Margin = new Thickness(0, 0, 0, 10) };
            System.Windows.Automation.AutomationProperties.SetName(image, _strings["webdeck.code"]);
            _content.Children.Add(image);
        }
        Add("webdeck.private");
        var address = new CheckBox { Content = _strings["webdeck.use_address"], IsChecked = _useAddress };
        address.Click += (_, _) =>
        {
            _useAddress = address.IsChecked == true;
            Refresh();
        };
        _content.Children.Add(address);
    }

    private TextBlock Add(string key)
    {
        var block = new TextBlock
        {
            Text = _strings[key], TextWrapping = TextWrapping.Wrap, TextAlignment = TextAlignment.Center,
            Margin = new Thickness(0, 0, 0, 10),
        };
        _content.Children.Add(block);
        return block;
    }

    private static BitmapImage Code(string text)
    {
        using var generator = new QRCodeGenerator();
        using var data = generator.CreateQrCode(text, QRCodeGenerator.ECCLevel.M);
        using var code = new PngByteQRCode(data);
        var image = new BitmapImage();
        image.BeginInit();
        image.CacheOption = BitmapCacheOption.OnLoad;
        image.StreamSource = new MemoryStream(code.GetGraphic(8));
        image.EndInit();
        return image;
    }
}
