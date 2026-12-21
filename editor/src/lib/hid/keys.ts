// Keys of a hotkey: KeyboardEvent.code (a physical key position) <-> HID usage ID (keyboard page 0x07), modifier bits
// of Hotkey.modifiers, and how to show them on macOS and Windows. HID usages name positions on a US keyboard, so a
// recorded key means the same key on the user's own layout.
import { MODIFIER } from "../model/types";

export type Platform = "macos" | "windows";

/** Named keys get a label from the string catalog (editor.key.<name>); the others show `glyph`. */
export interface KeyInfo {
  usage: number;
  code: string;
  glyph?: string;
  name?: string;
  macGlyph?: string;
  group: "letter" | "digit" | "symbol" | "edit" | "nav" | "function" | "numpad" | "system" | "intl";
}

const K: KeyInfo[] = [];
const add = (usage: number, code: string, group: KeyInfo["group"], label: { glyph?: string; name?: string; macGlyph?: string }) =>
  K.push({ usage, code, group, ...label });

for (let i = 0; i < 26; i++) {
  const ch = String.fromCharCode(65 + i);
  add(0x04 + i, `Key${ch}`, "letter", { glyph: ch });
}
for (let i = 1; i <= 9; i++) add(0x1d + i, `Digit${i}`, "digit", { glyph: String(i) });
add(0x27, "Digit0", "digit", { glyph: "0" });
add(0x28, "Enter", "edit", { name: "enter", macGlyph: "↩" });
add(0x29, "Escape", "edit", { name: "escape", macGlyph: "⎋" });
add(0x2a, "Backspace", "edit", { name: "backspace", macGlyph: "⌫" });
add(0x2b, "Tab", "edit", { name: "tab", macGlyph: "⇥" });
add(0x2c, "Space", "edit", { name: "space" });
add(0x2d, "Minus", "symbol", { glyph: "-" });
add(0x2e, "Equal", "symbol", { glyph: "=" });
add(0x2f, "BracketLeft", "symbol", { glyph: "[" });
add(0x30, "BracketRight", "symbol", { glyph: "]" });
add(0x31, "Backslash", "symbol", { glyph: "\\" });
add(0x32, "IntlHash", "intl", { glyph: "#" });
add(0x33, "Semicolon", "symbol", { glyph: ";" });
add(0x34, "Quote", "symbol", { glyph: "'" });
add(0x35, "Backquote", "symbol", { glyph: "`" });
add(0x36, "Comma", "symbol", { glyph: "," });
add(0x37, "Period", "symbol", { glyph: "." });
add(0x38, "Slash", "symbol", { glyph: "/" });
add(0x39, "CapsLock", "edit", { name: "caps_lock", macGlyph: "⇪" });
for (let i = 1; i <= 12; i++) add(0x39 + i, `F${i}`, "function", { glyph: `F${i}` });
add(0x46, "PrintScreen", "system", { name: "print_screen" });
add(0x47, "ScrollLock", "system", { name: "scroll_lock" });
add(0x48, "Pause", "system", { name: "pause" });
add(0x49, "Insert", "nav", { name: "insert" });
add(0x4a, "Home", "nav", { name: "home", macGlyph: "↖" });
add(0x4b, "PageUp", "nav", { name: "page_up", macGlyph: "⇞" });
add(0x4c, "Delete", "nav", { name: "delete", macGlyph: "⌦" });
add(0x4d, "End", "nav", { name: "end", macGlyph: "↘" });
add(0x4e, "PageDown", "nav", { name: "page_down", macGlyph: "⇟" });
add(0x4f, "ArrowRight", "nav", { glyph: "→" });
add(0x50, "ArrowLeft", "nav", { glyph: "←" });
add(0x51, "ArrowDown", "nav", { glyph: "↓" });
add(0x52, "ArrowUp", "nav", { glyph: "↑" });
add(0x53, "NumLock", "numpad", { name: "num_lock", macGlyph: "⌧" });
add(0x54, "NumpadDivide", "numpad", { glyph: "Num /" });
add(0x55, "NumpadMultiply", "numpad", { glyph: "Num *" });
add(0x56, "NumpadSubtract", "numpad", { glyph: "Num -" });
add(0x57, "NumpadAdd", "numpad", { glyph: "Num +" });
add(0x58, "NumpadEnter", "numpad", { name: "numpad_enter", macGlyph: "⌤" });
for (let i = 1; i <= 9; i++) add(0x58 + i, `Numpad${i}`, "numpad", { glyph: `Num ${i}` });
add(0x62, "Numpad0", "numpad", { glyph: "Num 0" });
add(0x63, "NumpadDecimal", "numpad", { glyph: "Num ." });
add(0x64, "IntlBackslash", "intl", { glyph: "§" });
add(0x65, "ContextMenu", "system", { name: "menu" });
add(0x67, "NumpadEqual", "numpad", { glyph: "Num =" });
for (let i = 13; i <= 24; i++) add(0x68 + i - 13, `F${i}`, "function", { glyph: `F${i}` });
add(0x85, "NumpadComma", "numpad", { glyph: "Num ," });
add(0x87, "IntlRo", "intl", { glyph: "ろ" });
add(0x88, "KanaMode", "intl", { glyph: "かな" });
add(0x89, "IntlYen", "intl", { glyph: "¥" });
add(0x8a, "Convert", "intl", { glyph: "変換" });
add(0x8b, "NonConvert", "intl", { glyph: "無変換" });
add(0x90, "Lang1", "intl", { glyph: "한/영" });
add(0x91, "Lang2", "intl", { glyph: "漢字" });

export const KEYS: readonly KeyInfo[] = K;
const BY_CODE = new Map(K.map((k) => [k.code, k]));
const BY_USAGE = new Map(K.map((k) => [k.usage, k]));

export function keyByCode(code: string): KeyInfo | undefined {
  return BY_CODE.get(code);
}

export function keyByUsage(usage: number): KeyInfo | undefined {
  return BY_USAGE.get(usage);
}

/** Modifier bit of a KeyboardEvent.code, or 0. Right-hand modifiers share the bit (Hotkey has one per modifier). */
export function modifierOfCode(code: string): number {
  if (code === "ControlLeft" || code === "ControlRight") return MODIFIER.ctrl;
  if (code === "ShiftLeft" || code === "ShiftRight") return MODIFIER.shift;
  if (code === "AltLeft" || code === "AltRight") return MODIFIER.alt;
  if (code === "MetaLeft" || code === "MetaRight" || code === "OSLeft" || code === "OSRight") return MODIFIER.gui;
  return 0;
}

/** The bits of the modifiers held down in a KeyboardEvent. */
export function modifiersOf(e: { ctrlKey: boolean; shiftKey: boolean; altKey: boolean; metaKey: boolean }): number {
  return (e.ctrlKey ? MODIFIER.ctrl : 0) | (e.shiftKey ? MODIFIER.shift : 0) | (e.altKey ? MODIFIER.alt : 0) | (e.metaKey ? MODIFIER.gui : 0);
}

export type ModifierName = "ctrl" | "shift" | "alt" | "gui";

/** Modifiers in the order each platform writes them: ⌃⌥⇧⌘ on macOS, Win+Ctrl+Alt+Shift on Windows. */
export function modifierOrder(platform: Platform): ModifierName[] {
  return platform === "macos" ? ["ctrl", "alt", "shift", "gui"] : ["gui", "ctrl", "alt", "shift"];
}

export const MAC_MODIFIER_GLYPH: Record<ModifierName, string> = { ctrl: "⌃", alt: "⌥", shift: "⇧", gui: "⌘" };

export function modifierNames(bits: number, platform: Platform): ModifierName[] {
  return modifierOrder(platform).filter((m) => bits & MODIFIER[m]);
}

/**
 * Collects a hotkey while keys go down: modifiers become bits, every other key a usage (at most `max`). Returns the
 * hotkey so far; a key without a HID usage is ignored (`unknown` is set).
 */
export interface Recording {
  modifiers: number;
  keycodes: number[];
  unknown: boolean;
}

export function recordKey(r: Recording, e: { code: string; ctrlKey: boolean; shiftKey: boolean; altKey: boolean; metaKey: boolean }, max = 6): Recording {
  const mod = modifierOfCode(e.code);
  const modifiers = r.modifiers | modifiersOf(e) | mod;
  if (mod) return { ...r, modifiers };
  const key = keyByCode(e.code);
  if (!key) return { ...r, modifiers, unknown: true };
  if (r.keycodes.includes(key.usage) || r.keycodes.length >= max) return { ...r, modifiers };
  return { modifiers, keycodes: [...r.keycodes, key.usage], unknown: r.unknown };
}
