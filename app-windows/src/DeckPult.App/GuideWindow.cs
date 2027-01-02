using System;
using System.Collections.Generic;
using System.Linq;
using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using DeckPult.Core;
using DeckPult.Core.Link;

namespace DeckPult.App;

/// <summary>
/// The first run, step by step (D-043), as the Mac app's <c>GuideView</c> without its step about macOS permissions. No
/// step is needed to go on; each says when it is done.
/// </summary>
internal sealed class GuideWindow : Window
{
    private static readonly string[] Steps = ["deck", "bluetooth", "pages"];
    private readonly Strings _strings;
    private readonly DeckRegistry _registry;
    private readonly Func<string, string> _nameOf;
    private readonly Action<string> _openPresets;
    private readonly Action<string> _openEditor;
    private readonly Action? _openBoardSetup;
    private readonly StackPanel _content = new() { Margin = new Thickness(20) };
    private int _step;

    public GuideWindow(Strings strings, DeckRegistry registry, Func<string, string> nameOf, Action<string> openPresets,
        Action<string> openEditor, Action? openBoardSetup)
    {
        _strings = strings;
        _registry = registry;
        _nameOf = nameOf;
        _openPresets = openPresets;
        _openEditor = openEditor;
        _openBoardSetup = openBoardSetup;
        Title = strings["guide.title"];
        Width = 560;
        Height = 420;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        Content = new ScrollViewer { VerticalScrollBarVisibility = ScrollBarVisibility.Auto, Content = _content };
        registry.Changed += OnDecksChanged;
        Closed += (_, _) => registry.Changed -= OnDecksChanged;
        Refresh();
    }

    private void OnDecksChanged() => Dispatcher.InvokeAsync(Refresh);

    private void Refresh()
    {
        _content.Children.Clear();
        Add(_strings.Get("guide.step", new Dictionary<string, string> { ["number"] = $"{_step + 1}", ["count"] = $"{Steps.Length}" }));
        Add(_strings[$"guide.{Steps[_step]}.title"]).FontSize = 20;
        var decks = _registry.Decks;
        switch (Steps[_step])
        {
            case "deck":
                Add(_strings["guide.deck.text_windows"]);
                Add(decks.Count > 0 ? Connected("guide.deck.connected", decks[0]) : _strings["guide.deck.waiting"]);
                if (decks.Count == 0 && _openBoardSetup is { } setUp)
                {
                    Add(_strings["guide.deck.new"]);
                    _content.Children.Add(Button(_strings["board.menu"], setUp));
                }
                break;
            case "bluetooth":
                Add(_strings["guide.bluetooth.text_windows"]);
                if (decks.FirstOrDefault(d => d.Links.Contains(LinkKind.Bluetooth)) is { } wireless)
                {
                    Add(Connected("guide.bluetooth.connected", wireless));
                    break;
                }
                if (decks.FirstOrDefault(d => d.Links.Contains(LinkKind.Usb)) is { } cabled)
                    Add(Connected("guide.bluetooth.cable", cabled));
                Add(_strings["guide.bluetooth.pair_windows"]);
                _content.Children.Add(Button(_strings["settings.permissions.open"], () =>
                    Process.Start(new ProcessStartInfo("ms-settings:bluetooth") { UseShellExecute = true })));
                break;
            default:
                Add(_strings["guide.pages.text"]);
                if (decks.Count == 0) Add(_strings["guide.deck.waiting"]);
                // One pair of buttons for each deck: the pages go to that one.
                foreach (var deck in decks)
                {
                    var id = deck.DeviceId;
                    if (decks.Count > 1) Add(_nameOf(id));
                    _content.Children.Add(Button(_strings["guide.pages.choose"], () => _openPresets(id)));
                    _content.Children.Add(Button(_strings["shell.editor.edit_deck"], () => _openEditor(id)));
                }
                Add(_strings["guide.end_windows"]);
                break;
        }
        var row = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 12, 0, 0) };
        if (_step > 0) row.Children.Add(Button(_strings["guide.back"], () => Go(-1)));
        var last = _step == Steps.Length - 1;
        var next = Button(_strings[last ? "guide.done" : "guide.next"], () =>
        {
            if (last) Close();
            else Go(1);
        });
        next.IsDefault = true;
        next.Margin = new Thickness(8, 4, 0, 4);
        row.Children.Add(next);
        _content.Children.Add(row);
    }

    private void Go(int by)
    {
        _step += by;
        Refresh();
    }

    private string Connected(string key, DeckSnapshot deck) =>
        _strings.Get(key, new Dictionary<string, string> { ["name"] = _nameOf(deck.DeviceId) });

    private TextBlock Add(string text)
    {
        var block = new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 0, 0, 10) };
        _content.Children.Add(block);
        return block;
    }

    private static Button Button(string title, Action click)
    {
        var button = new Button { Content = title, Padding = new Thickness(12, 3, 12, 3), Margin = new Thickness(0, 4, 0, 4), HorizontalAlignment = HorizontalAlignment.Left };
        button.Click += (_, _) => click();
        return button;
    }
}
