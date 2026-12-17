using System.Drawing;
using System.Windows;
using System.Windows.Forms;
using DeckPult.Core;

namespace DeckPult.App;

/// <summary>Tray-only app: no main window, a notification-area icon with a context menu.</summary>
public partial class App : System.Windows.Application
{
    private NotifyIcon? _tray;

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        var strings = Strings.System();

        var menu = new ContextMenuStrip();
        menu.Items.Add(new ToolStripLabel(strings["app.name"]) { Font = new Font(menu.Font, System.Drawing.FontStyle.Bold) });
        menu.Items.Add(new ToolStripLabel(strings["menu.no_device"]));
        menu.Items.Add(new ToolStripSeparator());
        menu.Items.Add(strings["menu.quit"], null, (_, _) => Shutdown());

        _tray = new NotifyIcon
        {
            // Placeholder until the project has its own icon.
            Icon = SystemIcons.Application,
            Text = strings["app.name"],
            ContextMenuStrip = menu,
            Visible = true,
        };
    }

    protected override void OnExit(ExitEventArgs e)
    {
        _tray?.Dispose(); // removes the icon from the tray immediately
        base.OnExit(e);
    }
}
