using System;
using System.Collections.Generic;
using System.Linq;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;
using DeckPult.Core;
using DeckPult.Core.Firmware;
using DeckPult.Core.Link;

namespace DeckPult.App;

/// <summary>Puts DeckPult on a new board: which board, which port, what is lost, then the progress (the Mac's <c>BoardSetupView</c>).</summary>
internal sealed class BoardWindow : Window
{
    private readonly Strings _strings;
    private readonly BoardFlasher _flasher;
    private readonly DeckRegistry _registry;
    private readonly Func<IReadOnlyList<string>> _boardPorts;
    private readonly Func<string, string> _nameOf;
    private readonly Action<string> _openEditor;
    private readonly StackPanel _content = new() { Margin = new Thickness(20) };
    // Which ports there are is looked up once a second.
    private readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromSeconds(1) };
    private IReadOnlyList<string> _ports = [];
    private string? _port;
    private int _board;

    public BoardWindow(Strings strings, BoardFlasher flasher, DeckRegistry registry, Func<IReadOnlyList<string>> boardPorts,
        Func<string, string> nameOf, Action<string> openEditor)
    {
        _strings = strings;
        _flasher = flasher;
        _registry = registry;
        _boardPorts = boardPorts;
        _nameOf = nameOf;
        _openEditor = openEditor;
        Title = strings["board.title"];
        Width = 460;
        SizeToContent = SizeToContent.Height;
        ResizeMode = ResizeMode.CanMinimize;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        Content = _content;
        flasher.Changed += OnChanged;
        registry.Changed += OnChanged;
        _timer.Tick += (_, _) => LookForPorts(redraw: false);
        _timer.Start();
        Closed += (_, _) =>
        {
            _timer.Stop();
            flasher.Changed -= OnChanged;
            registry.Changed -= OnChanged;
            flasher.Reset();
        };
        LookForPorts(redraw: true);
    }

    private void OnChanged() => Dispatcher.InvokeAsync(Refresh);

    private void LookForPorts(bool redraw)
    {
        if (_flasher.State.IsRunning) return;
        IReadOnlyList<string> found;
        try
        {
            found = _boardPorts();
        }
        catch (Exception ex) when (ex is IOException or System.ComponentModel.Win32Exception)
        {
            found = [];
        }
        var changed = !found.SequenceEqual(_ports);
        _ports = found;
        if (_port is null || !_ports.Contains(_port)) _port = _ports.Count > 0 ? _ports[0] : null;
        // Only when something changed: a redraw would close an open list.
        if (redraw || changed && _flasher.State.Stage == FlashStage.Idle) Refresh();
    }

    private void Refresh()
    {
        _content.Children.Clear();
        var state = _flasher.State;
        switch (state.Stage)
        {
            case FlashStage.Idle:
                Choice();
                break;
            case FlashStage.Checking or FlashStage.Erasing or FlashStage.Writing:
                Add(state.Stage switch
                {
                    FlashStage.Checking => _strings["board.checking"],
                    FlashStage.Erasing => _strings["board.erasing"],
                    _ => _strings.Get("board.writing", new Dictionary<string, string> { ["percent"] = $"{(int)(state.Part * 100)}" }),
                });
                _content.Children.Add(new ProgressBar
                {
                    Height = 14, Maximum = 1, Value = state.Part, IsIndeterminate = state.Stage != FlashStage.Writing,
                    Margin = new Thickness(0, 0, 0, 10),
                });
                Add(_strings["board.keep_cable"]);
                break;
            case FlashStage.KnownDeck:
                Add(_strings.Get("board.known", new Dictionary<string, string> { ["name"] = _nameOf(state.DeviceId) }));
                var replace = Button("board.replace", () => Install(state.DeviceId));
                replace.IsEnabled = _port is not null;
                Buttons(Button("common.cancel", Close), replace);
                break;
            case FlashStage.Done:
                var connected = _registry.Find(state.DeviceId) is not null;
                Add(_strings[connected ? "board.connected" : "board.done"]);
                Add(_strings[connected ? "board.next" : "board.replug"]);
                if (connected)
                    Buttons(Button("common.close", Close), Button("shell.editor.edit_deck", () =>
                    {
                        _openEditor(state.DeviceId);
                        Close();
                    }));
                else Buttons(Button("common.close", Close));
                break;
            default:
                Add(_strings[state.ProblemKey]);
                if (state.Problem is FlashProblem.NoAnswer or FlashProblem.Interrupted) Add(_strings["board.boot_button"]);
                Buttons(Button("common.cancel", Close), Button("board.again", _flasher.Reset));
                break;
        }
    }

    private void Choice()
    {
        Add(_strings["board.explain"]);
        Add(_strings["board.which"]);
        for (var i = 0; i < _flasher.Boards.Count; i++)
        {
            var index = i;
            var option = new RadioButton { Content = _flasher.Boards[i].Name, IsChecked = i == _board, Margin = new Thickness(0, 0, 0, 4) };
            option.Checked += (_, _) => _board = index;
            _content.Children.Add(option);
        }
        Add(_strings["board.cable"]);
        if (_ports.Count == 0)
        {
            Add(_strings["board.waiting"]);
            // Some makers' programs show no port at all until then.
            Add(_strings["board.not_found"]);
        }
        else
        {
            Add(_strings["board.port"]);
            var list = new ComboBox { ItemsSource = _ports, SelectedItem = _port, Margin = new Thickness(0, 0, 0, 10) };
            list.SelectionChanged += (_, _) => _port = list.SelectedItem as string;
            _content.Children.Add(list);
        }
        Add(_strings["board.warning"]).FontWeight = FontWeights.SemiBold;
        var install = Button("board.install", () => Install(null));
        install.IsEnabled = _port is not null && _board < _flasher.Boards.Count;
        Buttons(Button("common.cancel", Close), install);
    }

    private async void Install(string? replacing)
    {
        if (_port is not { } port || _board >= _flasher.Boards.Count) return;
        try
        {
            await _flasher.InstallAsync(_flasher.Boards[_board], port, replacing);
        }
        catch (Exception)
        {
            // The flasher has set its failed state; the window shows it.
        }
    }

    private TextBlock Add(string text)
    {
        var block = new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 0, 0, 10) };
        _content.Children.Add(block);
        return block;
    }

    private void Buttons(params Button[] buttons)
    {
        var row = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
        foreach (var button in buttons)
        {
            button.Margin = new Thickness(8, 0, 0, 0);
            row.Children.Add(button);
        }
        _content.Children.Add(row);
    }

    private Button Button(string key, Action click)
    {
        var button = new Button { Content = _strings[key], Padding = new Thickness(12, 3, 12, 3) };
        button.Click += (_, _) => click();
        return button;
    }
}
