// The list of actions beside the preview: each one becomes a ready tile when it is dragged onto the deck.
import type { HostAction, InstalledAppInfo, PluginActionDef, PluginManifest } from "../bridge/types";
import { defaultParams } from "../host/plugins";
import type { MessageKey } from "../i18n";
import { SYMBOLS } from "../icons/symbols";
import { type ActionKind, setActionKind } from "./commands";
import { MAX_TEXT_BYTES, cutToBytes } from "./doc";
import type { Tile } from "./types";

export interface PaletteItem {
  id: string;
  name: string;
  hint?: string;
  icon: string;
  /** The tile it makes, without a place and an id. */
  tile: Tile;
  /** What the computer does for it. */
  binding?: HostAction;
  /** A folder with a page of its own, made with the tile. */
  newPage?: boolean;
}

export interface PaletteGroup {
  id: string;
  name: string;
  items: PaletteItem[];
  /** Long, so closed until opened or searched. */
  folded?: boolean;
}

type Symbol = keyof typeof SYMBOLS;

/** The plugins' own live tiles say more than these built-in ones. */
const DOUBLES: Record<string, string> = { cpu: "cpu", memory: "ram", volume: "volume", clock: "clock" };

const PLUGIN_ICONS: Record<string, Symbol> = {
  confirm: "ok", cancel: "close", stop: "stop", status: "bell", limits: "charge", quick_prompt: "edit",
  left_half: "left", right_half: "right", left_third: "left", center_third: "minus", right_third: "right", maximize: "plus",
  next_display: "next", minimize_all: "down", cycle_windows: "refresh", play_pause: "play", now_playing: "audio", next: "next", prev: "prev",
  mic_mute: "microphone_off", volume: "volume_max", inbox: "envelope", open_mail: "envelope", disk: "save", disk_detail: "save",
  net_down: "download", net_up: "upload", ha_toggle: "power", ha_scene: "home", lamps_off: "close",
};

export interface PaletteSource {
  t: (key: MessageKey) => string;
  pluginText: (text?: string) => string;
  plugins: readonly PluginManifest[];
  apps: readonly InstalledAppInfo[];
  /** The page a new "Open a page" tile leads to; none on a deck with one page. */
  otherPage?: string;
}

const base = (kind: ActionKind, icon: Symbol, label = "", target = ""): Tile => {
  const tile: Tile = { ...setActionKind({ kind: "TILE_KIND_HID" }, kind, target), iconId: `sym:${icon}` };
  return label ? { ...tile, label: cutToBytes(label, MAX_TEXT_BYTES) } : tile;
};

function pluginIcon(plugin: PluginManifest, action: PluginActionDef): Symbol {
  return PLUGIN_ICONS[action.id] ?? (plugin.id === "smart-home" ? "lightbulb" : "settings");
}

export function paletteGroups({ t, pluginText, plugins, apps, otherPage }: PaletteSource): PaletteGroup[] {
  const item = (id: string, name: MessageKey, icon: Symbol, tile: Tile, binding?: HostAction): PaletteItem => ({ id, name: t(name), icon: `sym:${icon}`, tile, binding });
  const host = (id: string, name: MessageKey, icon: Symbol, binding: HostAction) => item(id, name, icon, base("host", icon), binding);
  const system = plugins.find((p) => p.id === "system-media");
  const live = (source: "clock" | "cpu" | "memory" | "volume", icon: Symbol): PaletteItem[] =>
    system?.actions.some((a) => a.id === DOUBLES[source])
      ? []
      : [item(`widget:${source}`, `editor.widget.source.${source}` as MessageKey, icon, { kind: "TILE_KIND_WIDGET" }, { kind: "widget", source, intervalSec: 5 })];

  const groups: PaletteGroup[] = [
    {
      id: "keys",
      name: t("editor.palette.group.keys"),
      items: [
        item("keys", "editor.action.kind.keys", "keyboard", base("keys", "keyboard")),
        item("toggle", "editor.action.kind.toggle", "power", { ...base("toggle", "power"), hidActions: [{ hotkey: {} }] }),
      ],
    },
    {
      id: "computer",
      name: t("editor.palette.group.computer"),
      items: [
        host("openApp", "editor.host.kind.openApp", "play", { kind: "openApp", app: "" }),
        host("openUrl", "editor.host.kind.openUrl", "gps", { kind: "openUrl", url: "https://" }),
        host("shell", "editor.host.kind.shell", "right", { kind: "shell", command: "" }),
        host("multi", "editor.host.kind.multi", "list", { kind: "multi", steps: [{ type: "openApp", app: "" }] }),
      ],
    },
    {
      id: "pages",
      name: t("editor.palette.group.pages"),
      items: [
        { ...item("folder", "editor.palette.new_folder", "directory", base("folder", "directory", t("editor.palette.folder_name"))), newPage: true },
        ...(otherPage ? [item("page", "editor.action.kind.folder", "copy", base("folder", "copy", "", otherPage))] : []),
        item("back", "editor.action.kind.back", "left", base("back", "left")),
      ],
    },
    {
      id: "live",
      name: t("editor.palette.group.live"),
      items: [
        ...live("clock", "loop"), ...live("cpu", "settings"), ...live("memory", "save"), ...live("volume", "volume_max"),
        item("dial", "editor.action.kind.encoder", "volume_mid", base("encoder", "volume_max"), { kind: "encoder", mode: "volume" }),
      ],
    },
  ];
  for (const plugin of plugins) {
    if (!plugin.actions.length) continue;
    groups.push({
      id: `plugin:${plugin.id}`,
      name: pluginText(plugin.name),
      folded: true,
      items: plugin.actions.map((action) => {
        const icon = pluginIcon(plugin, action);
        const name = pluginText(action.name);
        // A live tile gets its text and icon from the plugin; the clock is drawn as a widget, on the quiet ground.
        const clock = plugin.id === "system-media" && action.id === "clock";
        const tile = clock ? { kind: "TILE_KIND_WIDGET" } : action.isWidget ? setActionKind({ kind: "TILE_KIND_HID" }, "host") : base("host", icon, name);
        return {
          id: `plugin:${plugin.id}/${action.id}`, name, hint: pluginText(action.description), icon: `sym:${icon}`, tile,
          binding: { kind: "plugin", pluginId: plugin.id, actionId: action.id, params: defaultParams(action) },
        };
      }),
    });
  }
  if (apps.length)
    groups.push({
      id: "apps",
      name: t("editor.palette.group.apps"),
      folded: true,
      items: apps.map((app) => ({ id: `app:${app.bundleId || app.path || app.name}`, name: app.name, icon: "sym:play", tile: base("host", "play", app.name), binding: { kind: "openApp", app: app.bundleId || app.name } })),
    });
  return groups;
}

/** Groups with the items whose name, hint or group has every word of `query`. */
export function searchPalette(groups: readonly PaletteGroup[], query: string): PaletteGroup[] {
  const words = query.toLocaleLowerCase().split(/\s+/).filter(Boolean);
  if (!words.length) return [...groups];
  return groups.flatMap((g) => {
    const items = g.items.filter((i) => {
      const text = `${i.name} ${i.hint ?? ""} ${g.name}`.toLocaleLowerCase();
      return words.every((w) => text.includes(w));
    });
    return items.length ? [{ ...g, items, folded: false }] : [];
  });
}
