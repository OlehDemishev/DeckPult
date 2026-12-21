using System.ComponentModel;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using DeckPult.Core.Link;
using DeckPult.Core.Usb;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;
using static DeckPult.Windows.NativeMethods;

namespace DeckPult.Windows;

/// <summary>
/// COM ports on Windows without System.IO.Ports: SetupAPI lists present ports with their USB IDs, cfgmgr32 reports
/// plug and unplug, kernel32 opens the port as an overlapped handle. System.IO.Ports is avoided on purpose: its
/// background event thread throws on surprise removal and can take the process down.
/// </summary>
public sealed partial class WindowsSerialPorts : ISerialPortProvider, IDisposable
{
    private readonly ILinkLog _log;
    private readonly CmNotifyCallback _callback; // kept alive as long as the registration
    private IntPtr _notification;

    public WindowsSerialPorts(ILinkLog log)
    {
        _log = log;
        _callback = OnDeviceChange;
        Register();
    }

    public event Action? PortsChanged;

    [GeneratedRegex(@"VID_([0-9A-F]{4})", RegexOptions.IgnoreCase)]
    private static partial Regex VidPattern();

    [GeneratedRegex(@"PID_([0-9A-F]{4})", RegexOptions.IgnoreCase)]
    private static partial Regex PidPattern();

    public IReadOnlyList<SerialPortInfo> GetPorts()
    {
        var result = new List<SerialPortInfo>();
        var guid = GuidDevInterfaceComPort;
        var set = SetupDiGetClassDevs(ref guid, IntPtr.Zero, IntPtr.Zero, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == InvalidHandleValue) throw new Win32Exception(Marshal.GetLastWin32Error());
        try
        {
            var data = new SP_DEVINFO_DATA { cbSize = Marshal.SizeOf<SP_DEVINFO_DATA>() };
            for (var index = 0; SetupDiEnumDeviceInfo(set, index, ref data); index++)
            {
                var instanceId = InstanceId(set, ref data);
                if (instanceId is null || !instanceId.StartsWith("USB\\", StringComparison.OrdinalIgnoreCase)) continue;
                var vid = VidPattern().Match(instanceId);
                var pid = PidPattern().Match(instanceId);
                if (!vid.Success) continue;
                var portName = PortName(set, ref data);
                if (portName is null || !portName.StartsWith("COM", StringComparison.OrdinalIgnoreCase)) continue;
                result.Add(new SerialPortInfo(portName,
                    int.Parse(vid.Groups[1].Value, NumberStyles.HexNumber, CultureInfo.InvariantCulture),
                    pid.Success ? int.Parse(pid.Groups[1].Value, NumberStyles.HexNumber, CultureInfo.InvariantCulture) : 0,
                    instanceId));
            }
        }
        finally
        {
            SetupDiDestroyDeviceInfoList(set);
        }
        return result;
    }

    private static string? InstanceId(IntPtr set, ref SP_DEVINFO_DATA data)
    {
        var buffer = new char[512];
        return SetupDiGetDeviceInstanceId(set, ref data, buffer, buffer.Length, out var required) && required > 0
            ? new string(buffer, 0, Math.Min(required, buffer.Length)).TrimEnd('\0')
            : null;
    }

    private static string? PortName(IntPtr set, ref SP_DEVINFO_DATA data)
    {
        var hkey = SetupDiOpenDevRegKey(set, ref data, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (hkey == InvalidHandleValue || hkey == IntPtr.Zero) return null;
        using var key = RegistryKey.FromHandle(new SafeRegistryHandle(hkey, ownsHandle: true));
        return key.GetValue("PortName") as string;
    }

    public Task<Stream> OpenAsync(string portName, CancellationToken cancellationToken) =>
        // CreateFile on a USB CDC port can block for a while; never on the caller's (possibly UI) thread.
        Task.Run<Stream>(() => Open(portName), cancellationToken);

    private Stream Open(string portName)
    {
        var handle = CreateFile(@"\\.\" + portName, GENERIC_READ | GENERIC_WRITE, 0, IntPtr.Zero, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED, IntPtr.Zero);
        if (handle.IsInvalid)
        {
            var error = Marshal.GetLastWin32Error();
            handle.Dispose();
            if (error is ERROR_ACCESS_DENIED or ERROR_SHARING_VIOLATION)
                throw new SerialPortBusyException($"{portName} is in use");
            throw new IOException($"{portName}: open failed", new Win32Exception(error));
        }
        try
        {
            Configure(handle, portName);
            return new SerialPortStream(handle, portName);
        }
        catch
        {
            handle.Dispose();
            throw;
        }
    }

    /// <summary>
    /// DTR and RTS asserted, DTR first: on the ESP32 USB Serial/JTAG, RTS high with DTR low resets the chip, so that
    /// state must never appear. Both lines are already high when SetCommState runs, so it changes neither.
    /// Failing line or DCB calls are not fatal (LINK.md; pseudo terminals and some drivers have no modem lines).
    /// </summary>
    private void Configure(SafeFileHandle handle, string portName)
    {
        SetupComm(handle, 64 * 1024, 64 * 1024);
        if (!EscapeCommFunction(handle, SETDTR) || !EscapeCommFunction(handle, SETRTS))
            _log.Write(LogLevel.Debug, $"usb {portName}: DTR/RTS not supported ({Marshal.GetLastWin32Error()})");

        var dcb = new DCB { DCBlength = Marshal.SizeOf<DCB>() };
        if (GetCommState(handle, ref dcb))
        {
            dcb.BaudRate = 115_200; // ignored by USB CDC; never 1200 (that baud rate asks some ESP32 cores to reboot)
            dcb.ByteSize = 8;
            dcb.Parity = 0;
            dcb.StopBits = 0;
            dcb.Flags = (dcb.Flags & ~DcbKnownBits) | DcbBinary | DcbDtrControlEnable | DcbRtsControlEnable;
            if (!SetCommState(handle, ref dcb))
                _log.Write(LogLevel.Debug, $"usb {portName}: SetCommState failed ({Marshal.GetLastWin32Error()})");
        }
        else
        {
            _log.Write(LogLevel.Debug, $"usb {portName}: GetCommState failed ({Marshal.GetLastWin32Error()})");
        }

        // A read returns as soon as at least one byte is there and otherwise waits (practically) forever;
        // a write gives up after 2 s if the deck does not drain its buffer.
        var timeouts = new COMMTIMEOUTS
        {
            ReadIntervalTimeout = uint.MaxValue,
            ReadTotalTimeoutMultiplier = uint.MaxValue,
            ReadTotalTimeoutConstant = uint.MaxValue - 1,
            WriteTotalTimeoutMultiplier = 0,
            WriteTotalTimeoutConstant = 2000,
        };
        if (!SetCommTimeouts(handle, ref timeouts)) throw new IOException($"{portName}: SetCommTimeouts failed", new Win32Exception(Marshal.GetLastWin32Error()));
    }

    private void Register()
    {
        var filter = Marshal.AllocHGlobal(CmNotifyFilterSize);
        try
        {
            for (var i = 0; i < CmNotifyFilterSize; i++) Marshal.WriteByte(filter, i, 0);
            Marshal.WriteInt32(filter, 0, CmNotifyFilterSize);                         // cbSize
            Marshal.WriteInt32(filter, 8, CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE);      // FilterType
            Marshal.Copy(GuidDevInterfaceComPort.ToByteArray(), 0, filter + 16, 16);   // u.DeviceInterface.ClassGuid
            var result = CM_Register_Notification(filter, IntPtr.Zero, _callback, out _notification);
            if (result != CR_SUCCESS)
            {
                _notification = IntPtr.Zero;
                // Not fatal: UsbLinkManager also scans every 5 s.
                _log.Write(LogLevel.Warning, $"usb: plug notifications unavailable (CONFIGRET {result})");
            }
        }
        finally
        {
            Marshal.FreeHGlobal(filter);
        }
    }

    private int OnDeviceChange(IntPtr hNotify, IntPtr context, int action, IntPtr eventData, int eventDataSize)
    {
        // Runs on a system thread pool thread. Never throw, never block, never unregister from here.
        try
        {
            ThreadPool.QueueUserWorkItem(_ => PortsChanged?.Invoke());
        }
        catch (Exception)
        {
            // Swallowed on purpose: an exception must not cross into native code.
        }
        return 0;
    }

    public void Dispose()
    {
        if (_notification != IntPtr.Zero)
        {
            CM_Unregister_Notification(_notification);
            _notification = IntPtr.Zero;
        }
        GC.KeepAlive(_callback);
    }
}

/// <summary>
/// An open COM port. Reads that the driver completes with no data are retried, so a read returns 0 only when the
/// port is gone. Closing lowers RTS before DTR, again never passing through "RTS high, DTR low".
/// </summary>
internal sealed class SerialPortStream : Stream
{
    private readonly SafeFileHandle _handle;
    private readonly FileStream _stream;
    private readonly string _portName;
    private int _disposed;

    public SerialPortStream(SafeFileHandle handle, string portName)
    {
        _handle = handle;
        _portName = portName;
        _stream = new FileStream(handle, FileAccess.ReadWrite, bufferSize: 0, isAsync: true);
    }

    public override bool CanRead => true;
    public override bool CanWrite => true;
    public override bool CanSeek => false;
    public override long Length => throw new NotSupportedException();
    public override long Position { get => throw new NotSupportedException(); set => throw new NotSupportedException(); }

    public override async ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken cancellationToken = default)
    {
        for (var empty = 0; empty < 1000; empty++)
        {
            var count = await _stream.ReadAsync(buffer, cancellationToken).ConfigureAwait(false);
            if (count > 0) return count;
            await Task.Delay(10, cancellationToken).ConfigureAwait(false);
        }
        throw new IOException($"{_portName}: no data and no error from the driver");
    }

    public override Task<int> ReadAsync(byte[] buffer, int offset, int count, CancellationToken cancellationToken) =>
        ReadAsync(buffer.AsMemory(offset, count), cancellationToken).AsTask();

    public override ValueTask WriteAsync(ReadOnlyMemory<byte> buffer, CancellationToken cancellationToken = default) =>
        _stream.WriteAsync(buffer, cancellationToken);

    public override Task WriteAsync(byte[] buffer, int offset, int count, CancellationToken cancellationToken) =>
        _stream.WriteAsync(buffer, offset, count, cancellationToken);

    public override Task FlushAsync(CancellationToken cancellationToken) => Task.CompletedTask;
    public override void Flush() { }
    public override int Read(byte[] buffer, int offset, int count) => ReadAsync(buffer, offset, count).GetAwaiter().GetResult();
    public override void Write(byte[] buffer, int offset, int count) => WriteAsync(buffer, offset, count).GetAwaiter().GetResult();
    public override long Seek(long offset, SeekOrigin origin) => throw new NotSupportedException();
    public override void SetLength(long value) => throw new NotSupportedException();

    protected override void Dispose(bool disposing)
    {
        if (disposing && Interlocked.Exchange(ref _disposed, 1) == 0)
        {
            if (!_handle.IsClosed)
            {
                // Fails harmlessly when the device is already gone.
                EscapeCommFunction(_handle, CLRRTS);
                EscapeCommFunction(_handle, CLRDTR);
            }
            try
            {
                _stream.Dispose();
            }
            catch (IOException)
            {
                // Surprise removal: the handle is closed anyway.
            }
            catch (UnauthorizedAccessException)
            {
            }
        }
        base.Dispose(disposing);
    }
}
