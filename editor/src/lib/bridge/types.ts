// Messages between the editor and the app (docs/EDITOR.md, "Bridge: editor <-> app").
import type { LayoutDoc } from "../model/types";

export type ErrorCode =
  | "bad_request"
  | "unknown_method"
  | "not_found"
  | "invalid_layout"
  | "invalid_icon"
  | "storage"
  | "busy"
  /** Editor side only: no answer in time, or no app at all. */
  | "no_answer";

export type SyncState = "none" | "draft" | "pending" | "sending" | "pulling" | "synced" | "conflict" | "failed";
export type SyncError = "link" | "rejected" | "storage_full" | "timeout";

export interface Sync {
  state: SyncState;
  progress: number | null;
  error: SyncError | null;
}

export type LinkKind = "usb" | "bluetooth" | "wifi";

export interface Device {
  deviceId: string;
  name: string;
  boardId: string;
  width: number;
  height: number;
  shape: "rect" | "round";
  usbHid: boolean;
  ble: boolean;
  wifi: boolean;
  connected: boolean;
  link: LinkKind | null;
  firmwareVersion: string;
  firmwareMismatch: boolean;
  /** The deck shows light colours (D-058). An app without that setting leaves it out. */
  light?: boolean;
  sync: Sync;
}

/** What the computer shows on a tile of a connected deck, over the layout's own look (`TileUpdate`). */
export interface LiveTile {
  pageId: string;
  keyId: string;
  label?: string;
  valueText?: string;
  /** 0 to 1. */
  progress?: number;
  bgColor?: number;
  iconId?: string;
  on?: boolean;
}

export interface AppInfo {
  platform: "macos" | "windows";
  appVersion: string;
  language: "en" | "de" | "uk";
}

export type HostStep =
  | { type: "openApp"; app: string }
  | { type: "openUrl"; url: string }
  | { type: "shell"; command: string; workingDir?: string }
  | { type: "switchPage"; pageId: string }
  | { type: "delay"; ms: number };

export type WidgetSource = "clock" | "cpu" | "memory" | "volume" | "shell";
export type EncoderMode = "volume" | "shell";

export interface PluginField {
  key: string;
  label: string;
  type: "text" | "password" | "number" | "boolean" | "select" | "textarea";
  placeholder?: string;
  defaultValue?: string | number | boolean;
  options?: Array<{ value: string; label: string }>;
  required?: boolean;
  /** Settings: the editor has its own place for it (the lamp wizard); not in the form. */
  managed?: boolean;
  /** Action parameters: for keys only; a dial turns this value itself. */
  keyOnly?: boolean;
  /** Action parameters, `select`: more options from this setting, a JSON list of `{value, label}`. */
  optionsFrom?: string;
  /** Settings: the plugin fills it in, the user reads it. */
  readOnly?: boolean;
  /** Settings: an order to the plugin, sent once and then emptied (a pairing code). */
  once?: boolean;
}

export interface PluginActionDef {
  id: string;
  name: string;
  description: string;
  supportsEncoder?: boolean;
  isWidget?: boolean;
  params: PluginField[];
}

export interface PluginManifest {
  id: string;
  name: string;
  version: string;
  description: string;
  actions: PluginActionDef[];
  settings: PluginField[];
}

/** Why the host app has no plugins running. */
export type PluginProblem = "node_missing" | "host_missing" | "crashed";

export type HostAction =
  | { kind: "openApp"; app: string; switchPageId?: string }
  | { kind: "openUrl"; url: string; switchPageId?: string }
  | { kind: "shell"; command: string; workingDir?: string; switchPageId?: string }
  | { kind: "multi"; steps: HostStep[] }
  | { kind: "switchPage"; pageId: string }
  | { kind: "toggle"; onSteps: HostStep[]; offSteps: HostStep[] }
  | { kind: "widget"; source: WidgetSource; intervalSec: number; command?: string; workingDir?: string }
  | { kind: "encoder"; mode: EncoderMode; cwCommand?: string; ccwCommand?: string; pressCommand?: string; workingDir?: string }
  | { kind: "plugin"; pluginId: string; actionId: string; params: Record<string, unknown> };

export interface AppRule {
  id: string;
  app: string;
  appName?: string;
  pageId: string;
  enabled: boolean;
}

export interface HostActionsConfig {
  format: number;
  bindings: Record<string, HostAction>;
  appRules: AppRule[];
  autoSwitchEnabled: boolean;
}

export interface InstalledAppInfo {
  name: string;
  bundleId: string;
  path: string;
}

export interface Methods {
  "app.info": { params: Record<string, never>; result: AppInfo };
  "devices.list": { params: Record<string, never>; result: { devices: Device[]; selected: string | null } };
  "device.rename": { params: { deviceId: string; name: string }; result: Record<string, never> };
  "device.forget": { params: { deviceId: string }; result: Record<string, never> };
  "tiles.get": { params: { deviceId: string }; result: { tiles: LiveTile[] } };
  "layout.get": { params: { deviceId: string }; result: { layout: LayoutDoc | null; sync: Sync } };
  "layout.save": { params: { deviceId: string; layout: LayoutDoc }; result: { layout: LayoutDoc } };
  "layout.send": { params: { deviceId: string }; result: Record<string, never> };
  "layout.resolve": { params: { deviceId: string; keep: "computer" | "deck" }; result: Record<string, never> };
  "icon.put": { params: { data: string }; result: { iconId: string } };
  "icon.get": { params: { iconId: string }; result: { data: string } };
  "actions.get": { params: { deviceId: string }; result: { config: HostActionsConfig; approvedHashes: string[] } };
  "actions.save": { params: { deviceId: string; config: HostActionsConfig }; result: { config: HostActionsConfig; approvedHashes: string[] } };
  "actions.approve": { params: { command: string; workingDir?: string }; result: { hash: string; approvedHashes: string[] } };
  "actions.revoke": { params: { hash: string }; result: { approvedHashes: string[] } };
  "actions.test": { params: { deviceId: string; pageId: string; keyId: string }; result: { ok: boolean; error?: string } };
  "apps.list": { params: Record<string, never>; result: { apps: InstalledAppInfo[] } };
  "apps.approval": { params: { app: string }; result: { needed: boolean; approved: boolean } };
  "apps.approve": { params: { app: string }; result: { needed: boolean; approved: boolean } };
  "apps.revoke": { params: { app: string }; result: { needed: boolean; approved: boolean } };
  "plugins.list": { params: Record<string, never>; result: { plugins: PluginManifest[]; connected: boolean; problem?: PluginProblem | null } };
  "plugins.getSettings": { params: { pluginId: string }; result: { settings: Record<string, unknown> } };
  "plugins.saveSettings": { params: { pluginId: string; settings: Record<string, unknown> }; result: { settings: Record<string, unknown> } };
}

export type Method = keyof Methods;

export interface Events {
  "devices.changed": { devices: Device[] };
  "tiles.changed": { deviceId: string; tiles: LiveTile[] };
  "device.select": { deviceId: string };
  "home.open": Record<string, never>;
  "presets.open": Record<string, never>;
  "layout.changed": { deviceId: string; layout: LayoutDoc };
  "sync.changed": { deviceId: string; sync: Sync };
}

export type EventName = keyof Events;

export class BridgeError extends Error {
  constructor(
    readonly code: ErrorCode,
    readonly detail?: string,
  ) {
    super(detail ? `${code}: ${detail}` : code);
  }
}
