using Microsoft.Win32;

namespace DeckPult.Windows;

/// <summary>Whether Windows shows applications in light colours, for decks that follow this computer.</summary>
public static class WindowsTheme
{
    private const string Key = @"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize";

    public static bool IsLight()
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(Key);
            // Missing = a Windows that never changed it: light.
            return key?.GetValue("AppsUseLightTheme") is not int value || value != 0;
        }
        catch (Exception ex) when (ex is System.Security.SecurityException or IOException or UnauthorizedAccessException)
        {
            return true;
        }
    }
}
