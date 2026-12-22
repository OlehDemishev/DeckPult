using System.Runtime.InteropServices;
using System.Text;
using DeckPult.Core.Actions;

namespace DeckPult.Windows;

/// <summary>Processor and memory use, and the code page commands print in.</summary>
public static class WindowsLoad
{
    private static readonly Lazy<Encoding> Console = new(() =>
    {
        // Part of .NET itself, but only on request.
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
        try
        {
            return Encoding.GetEncoding((int)NativeMethods.GetOEMCP());
        }
        catch (Exception ex) when (ex is ArgumentException or NotSupportedException)
        {
            return Encoding.Latin1;
        }
    });

    /// <summary>What a new console, and so cmd.exe without a window, prints in.</summary>
    public static Encoding ConsoleEncoding => Console.Value;

    public static CpuTimes? ReadCpuTimes() =>
        NativeMethods.GetSystemTimes(out var idle, out var kernel, out var user) ? new CpuTimes(idle, kernel + user) : null;

    /// <summary>The share of physical memory in use, as Task Manager shows it.</summary>
    public static double? ReadMemory()
    {
        var status = new NativeMethods.MEMORYSTATUSEX { dwLength = (uint)Marshal.SizeOf<NativeMethods.MEMORYSTATUSEX>() };
        return NativeMethods.GlobalMemoryStatusEx(ref status) ? status.dwMemoryLoad / 100.0 : null;
    }
}
