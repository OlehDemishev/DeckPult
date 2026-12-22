using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using DeckPult.Core.Wifi;
using static DeckPult.Windows.NativeMethods;

namespace DeckPult.Windows;

/// <summary>
/// DPAPI for the current Windows user (CryptProtectData without CRYPTPROTECT_LOCAL_MACHINE): another user of the
/// computer cannot decrypt the link keys and plugin settings. Called directly through crypt32 so no package is needed.
/// </summary>
public sealed class DpapiProtector(string purpose = "DeckPult link key v1") : ISecretProtector
{
    /// <summary>Keeps what was written for one purpose from being read as another's. No secret.</summary>
    private readonly byte[] _entropy = System.Text.Encoding.UTF8.GetBytes(purpose);

    public byte[] Protect(byte[] plain) => Transform(plain, protect: true);

    public byte[] Unprotect(byte[] protectedData) => Transform(protectedData, protect: false);

    private byte[] Transform(byte[] input, bool protect)
    {
        var inputHandle = GCHandle.Alloc(input, GCHandleType.Pinned);
        var entropyHandle = GCHandle.Alloc(_entropy, GCHandleType.Pinned);
        try
        {
            var inBlob = new DATA_BLOB { cbData = input.Length, pbData = inputHandle.AddrOfPinnedObject() };
            var entropyBlob = new DATA_BLOB { cbData = _entropy.Length, pbData = entropyHandle.AddrOfPinnedObject() };
            var ok = protect
                ? CryptProtectData(ref inBlob, null, ref entropyBlob, IntPtr.Zero, IntPtr.Zero, CRYPTPROTECT_UI_FORBIDDEN, out var outBlob)
                : CryptUnprotectData(ref inBlob, IntPtr.Zero, ref entropyBlob, IntPtr.Zero, IntPtr.Zero, CRYPTPROTECT_UI_FORBIDDEN, out outBlob);
            if (!ok) throw new CryptographicException("DPAPI failed", new Win32Exception(Marshal.GetLastWin32Error()));
            try
            {
                var output = new byte[outBlob.cbData];
                Marshal.Copy(outBlob.pbData, output, 0, outBlob.cbData);
                return output;
            }
            finally
            {
                // Plain key material must not linger in freed memory.
                for (var i = 0; i < outBlob.cbData; i++) Marshal.WriteByte(outBlob.pbData, i, 0);
                LocalFree(outBlob.pbData);
            }
        }
        finally
        {
            inputHandle.Free();
            entropyHandle.Free();
        }
    }
}
