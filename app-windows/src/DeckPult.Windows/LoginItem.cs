using Microsoft.Win32;

namespace DeckPult.Windows;

/// <summary>"Open DeckPult at login": the user's Run key, no administrator rights.</summary>
public static class LoginItem
{
    private const string Key = @"Software\Microsoft\Windows\CurrentVersion\Run";
    private const string Name = "DeckPult";

    /// <summary>Whether this copy of the app opens at login.</summary>
    public static bool IsEnabled(string executable)
    {
        try
        {
            using var key = Registry.CurrentUser.OpenSubKey(Key);
            return string.Equals(key?.GetValue(Name) as string, Value(executable), StringComparison.OrdinalIgnoreCase);
        }
        catch (Exception ex) when (ex is System.Security.SecurityException or IOException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    /// <returns>False if Windows did not take the change.</returns>
    public static bool Set(string executable, bool enabled)
    {
        try
        {
            using var key = Registry.CurrentUser.CreateSubKey(Key);
            if (enabled) key.SetValue(Name, Value(executable));
            else key.DeleteValue(Name, throwOnMissingValue: false);
            return true;
        }
        catch (Exception ex) when (ex is System.Security.SecurityException or IOException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    private static string Value(string executable) => $"\"{executable}\"";
}
