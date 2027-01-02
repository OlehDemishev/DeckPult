using DeckPult.Protocol;

namespace DeckPult.Core.Actions;

/// <summary>One half of a key press, as Windows' <c>SendInput</c> takes it.</summary>
/// <param name="VirtualKey">Set for the media keys; else 0.</param>
/// <param name="Scan">A scan code (the key's position, whatever the layout) or, with <paramref name="Unicode"/>, a character.</param>
public readonly record struct KeyStroke(ushort VirtualKey, ushort Scan, bool Extended, bool Unicode, bool Up);

/// <summary>
/// What a deck without USB and Bluetooth would have typed (the web deck), as key strokes. Hotkeys go by position, text by
/// character, so neither depends on the keyboard layout.
/// </summary>
public static class KeyStrokes
{
    private const ushort Extended = 0x100;

    /// <summary>HID usage (keyboard page) to scan code of set 1. Pause is missing: it is no single code.</summary>
    private static readonly Dictionary<uint, ushort> Scans = Table();

    private static Dictionary<uint, ushort> Table()
    {
        var map = new Dictionary<uint, ushort>();
        void Run(uint first, params ushort[] codes)
        {
            for (var i = 0; i < codes.Length; i++) map[first + (uint)i] = codes[i];
        }
        // Letters A to Z, digits 1 to 0.
        Run(0x04, 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32, 0x31, 0x18, 0x19, 0x10, 0x13,
            0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C);
        Run(0x1E, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B);
        // Enter, Escape, Backspace, Tab, Space and the signs, Caps Lock.
        Run(0x28, 0x1C, 0x01, 0x0E, 0x0F, 0x39, 0x0C, 0x0D, 0x1A, 0x1B, 0x2B, 0x2B, 0x27, 0x28, 0x29, 0x33, 0x34, 0x35, 0x3A);
        // F1 to F12.
        Run(0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58);
        Run(0x46, Extended | 0x37, 0x46);
        // Insert to arrows, Num Lock, the number pad.
        Run(0x49, Extended | 0x52, Extended | 0x47, Extended | 0x49, Extended | 0x53, Extended | 0x4F, Extended | 0x51,
            Extended | 0x4D, Extended | 0x4B, Extended | 0x50, Extended | 0x48, Extended | 0x45, Extended | 0x35, 0x37, 0x4A, 0x4E,
            Extended | 0x1C, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49, 0x52, 0x53, 0x56, Extended | 0x5D);
        map[0x67] = 0x59;
        // F13 to F24.
        Run(0x68, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x76);
        return map;
    }

    // ctrl, shift, alt, Windows key: the bits of Hotkey.modifiers.
    private static readonly (uint Bit, ushort Scan)[] Modifiers = [(1, 0x1D), (2, 0x2A), (4, 0x38), (8, Extended | 0x5B)];

    private static KeyStroke Key(ushort code, bool up) => new(0, (ushort)(code & 0xFF), code >= Extended, false, up);

    /// <summary>
    /// The groups to send one after another, each at once, so that nothing stays pressed if a later one is not sent.
    /// </summary>
    /// <exception cref="NotSupportedException">A key Windows has no code for.</exception>
    public static IReadOnlyList<IReadOnlyList<KeyStroke>> For(HidAction action)
    {
        switch (action.KindCase)
        {
            case HidAction.KindOneofCase.Hotkey:
            {
                var keys = Modifiers.Where(m => (action.Hotkey.Modifiers & m.Bit) != 0).Select(m => m.Scan).ToList();
                foreach (var usage in action.Hotkey.Keycodes)
                    keys.Add(Scans.TryGetValue(usage, out var scan) ? scan : throw new NotSupportedException($"no key for HID usage {usage}"));
                return [[.. keys.Select(k => Key(k, up: false)), .. keys.AsEnumerable().Reverse().Select(k => Key(k, up: true))]];
            }
            case HidAction.KindOneofCase.Text:
            {
                var groups = new List<IReadOnlyList<KeyStroke>>();
                foreach (var c in action.Text.Replace("\r\n", "\n", StringComparison.Ordinal))
                {
                    if (c is '\n' or '\r' or '\t')
                    {
                        var code = (ushort)(c == '\t' ? 0x0F : 0x1C);
                        groups.Add([Key(code, false), Key(code, true)]);
                    }
                    else groups.Add([new KeyStroke(0, c, false, true, false), new KeyStroke(0, c, false, true, true)]);
                }
                return groups;
            }
            case HidAction.KindOneofCase.Media:
            {
                ushort vk = action.Media switch
                {
                    MediaKey.PlayPause => 0xB3,
                    MediaKey.Next => 0xB0,
                    MediaKey.Prev => 0xB1,
                    MediaKey.VolumeUp => 0xAF,
                    MediaKey.VolumeDown => 0xAE,
                    MediaKey.Mute => 0xAD,
                    _ => 0,
                };
                return vk == 0 ? [] : [[new KeyStroke(vk, 0, false, false, false), new KeyStroke(vk, 0, false, false, true)]];
            }
            default:
                return [];
        }
    }
}
