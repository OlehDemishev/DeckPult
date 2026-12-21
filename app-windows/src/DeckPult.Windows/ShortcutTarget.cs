using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;

namespace DeckPult.Windows;

/// <summary>Reads the file a .lnk shortcut starts, through the shell's own ShellLink object (shobjidl_core.h).</summary>
internal static class ShortcutTarget
{
    private const int MaxPath = 260;
    private const uint SLGP_RAWPATH = 0x4;
    private const int STGM_READ = 0;

    /// <summary>IShellLinkW; only its first method is used, so the rest of the table is not declared.</summary>
    [ComImport, Guid("000214F9-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IShellLinkW
    {
        [PreserveSig]
        int GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder file, int size, IntPtr findData, uint flags);
    }

    [ComImport, Guid("00021401-0000-0000-C000-000000000046")]
    private class ShellLink;

    /// <summary>Must run on a single-threaded apartment thread. Null if the shortcut names no file (e.g. a store app).</summary>
    public static string? Read(string shortcut)
    {
        object? link = null;
        try
        {
            link = new ShellLink();
            ((IPersistFile)link).Load(shortcut, STGM_READ);
            var path = new StringBuilder(MaxPath);
            if (((IShellLinkW)link).GetPath(path, path.Capacity, IntPtr.Zero, SLGP_RAWPATH) != 0) return null;
            var text = Environment.ExpandEnvironmentVariables(path.ToString());
            return text.Length > 0 ? text : null;
        }
        catch (Exception ex) when (ex is COMException or InvalidCastException or IOException or UnauthorizedAccessException)
        {
            return null;
        }
        finally
        {
            if (link is not null) Marshal.FinalReleaseComObject(link);
        }
    }
}
