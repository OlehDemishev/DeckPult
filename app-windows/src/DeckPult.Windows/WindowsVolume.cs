using System.Runtime.InteropServices;
using DeckPult.Core.Actions;
using DeckPult.Core.Link;

namespace DeckPult.Windows;

/// <summary>
/// Volume and mute of the default output (Core Audio, mmdeviceapi.h and endpointvolume.h). The output is looked up for
/// every call, so a change of headphones or speakers needs no handling here. Safe from any thread.
/// </summary>
public sealed class WindowsVolume(ILinkLog log)
{
    private readonly object _gate = new();
    private bool _failureLogged;
    /// <summary>
    /// A turn that follows within a second goes on from the level last asked for: some outputs round to coarse steps,
    /// and small turns would then get lost.
    /// </summary>
    private (int Percent, long At)? _turn;

    public VolumeLevel? Read() => With(Level);

    /// <summary>Changes the volume by percent points and ends mute.</summary>
    public VolumeLevel? Change(int percentPoints) => With(volume =>
    {
        var from = _turn is { } turn && Environment.TickCount64 - turn.At < 1000 ? turn.Percent : Level(volume).Percent;
        var next = Math.Clamp(from + percentPoints, 0, 100);
        volume.SetMasterVolumeLevelScalar(next / 100f, IntPtr.Zero);
        volume.SetMute(false, IntPtr.Zero);
        _turn = (next, Environment.TickCount64);
        return new VolumeLevel(next, false);
    });

    public VolumeLevel? ToggleMute() => With(volume =>
    {
        var level = Level(volume);
        volume.SetMute(!level.Muted, IntPtr.Zero);
        return level with { Muted = !level.Muted };
    });

    private static VolumeLevel Level(CoreAudio.IAudioEndpointVolume volume)
    {
        volume.GetMasterVolumeLevelScalar(out var scalar);
        volume.GetMute(out var muted);
        return new VolumeLevel((int)Math.Round(Math.Clamp(scalar, 0f, 1f) * 100), muted);
    }

    private VolumeLevel? With(Func<CoreAudio.IAudioEndpointVolume, VolumeLevel> use)
    {
        lock (_gate)
        {
            object? enumerator = null, device = null, volume = null;
            try
            {
                enumerator = new CoreAudio.MMDeviceEnumerator();
                ((CoreAudio.IMMDeviceEnumerator)enumerator).GetDefaultAudioEndpoint(CoreAudio.ERender, CoreAudio.EMultimedia, out var found);
                device = found;
                var id = typeof(CoreAudio.IAudioEndpointVolume).GUID;
                found.Activate(ref id, CoreAudio.CLSCTX_ALL, IntPtr.Zero, out volume);
                var level = use((CoreAudio.IAudioEndpointVolume)volume);
                _failureLogged = false;
                return level;
            }
            catch (Exception ex) when (ex is COMException or InvalidCastException or UnauthorizedAccessException or FileNotFoundException)
            {
                // No output (E_NOTFOUND), one that went away just now, or no audio service. Said once, not every few seconds.
                if (!_failureLogged) log.Write(LogLevel.Info, $"no volume to control (0x{ex.HResult:X8})");
                _failureLogged = true;
                return null;
            }
            finally
            {
                foreach (var com in new[] { volume, device, enumerator })
                    if (com is not null) Marshal.ReleaseComObject(com);
            }
        }
    }
}

/// <summary>The part of Core Audio this app uses. Methods are in vtable order; the ones not used keep their place.</summary>
internal static class CoreAudio
{
    public const int ERender = 0;
    public const int EMultimedia = 1;
    public const int CLSCTX_ALL = 0x17;

    [ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
    public class MMDeviceEnumerator;

    [ComImport, Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface IMMDeviceEnumerator
    {
        void EnumAudioEndpoints(int dataFlow, int stateMask, out IntPtr devices);
        void GetDefaultAudioEndpoint(int dataFlow, int role, out IMMDevice device);
    }

    [ComImport, Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface IMMDevice
    {
        void Activate(ref Guid interfaceId, int classContext, IntPtr activationParams,
            [MarshalAs(UnmanagedType.IUnknown)] out object instance);
    }

    [ComImport, Guid("5CDF2C82-841E-4546-9722-0CF74078229A"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    public interface IAudioEndpointVolume
    {
        void RegisterControlChangeNotify(IntPtr notify);
        void UnregisterControlChangeNotify(IntPtr notify);
        void GetChannelCount(out uint count);
        void SetMasterVolumeLevel(float decibels, IntPtr eventContext);
        void SetMasterVolumeLevelScalar(float level, IntPtr eventContext);
        void GetMasterVolumeLevel(out float decibels);
        void GetMasterVolumeLevelScalar(out float level);
        void SetChannelVolumeLevel(uint channel, float decibels, IntPtr eventContext);
        void SetChannelVolumeLevelScalar(uint channel, float level, IntPtr eventContext);
        void GetChannelVolumeLevel(uint channel, out float decibels);
        void GetChannelVolumeLevelScalar(uint channel, out float level);
        void SetMute([MarshalAs(UnmanagedType.Bool)] bool muted, IntPtr eventContext);
        void GetMute([MarshalAs(UnmanagedType.Bool)] out bool muted);
    }
}
