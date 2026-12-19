// DeckPult Plugin SDK (D-060, D-061). Shared by the plugin-host runtime and all first-party plugins.
//
// Texts for the user in a manifest (name, description, label, placeholder) are keys of `i18n/*.json`. The editor shows a
// text that is no key as it is: that is for third-party plugins, first-party ones have no text of their own.
import type { Translate } from "./text.js";

export type FieldType = "text" | "password" | "number" | "boolean" | "select" | "textarea";

export interface SchemaField {
  key: string;
  label: string;
  type: FieldType;
  placeholder?: string;
  defaultValue?: string | number | boolean;
  options?: Array<{ value: string; label: string }>;
  required?: boolean;
  /** Settings only: the plugin fills it in, the user reads it. */
  readOnly?: boolean;
  /** Settings only: an order to the plugin (a pairing code, say). The editor sends it once and empties the field. */
  once?: boolean;
}

export interface PluginActionDef {
  id: string;
  name: string;
  description: string;
  /** Whether this action also handles virtual encoder turns (delta/layer/pressed). */
  supportsEncoder?: boolean;
  /** Whether this action pushes live TileUpdates while visible. */
  isWidget?: boolean;
  params: SchemaField[];
}

export interface PluginManifest {
  id: string;
  name: string;
  version: string;
  description: string;
  actions: PluginActionDef[];
  settings: SchemaField[];
}

export interface TileTarget {
  deviceId: string;
  pageId: string;
  keyId: string;
}

export interface TileUpdatePayload extends TileTarget {
  label?: string;
  iconId?: string;
  bgColor?: number;
  valueText?: string;
  progress?: number;
  toggleState?: boolean;
}

export interface KeyActionEvent extends TileTarget {
  pluginId: string;
  actionId: string;
  params: Record<string, unknown>;
}

export interface EncoderActionEvent extends KeyActionEvent {
  delta: number;
  layer: number;
  pressed: boolean;
}

export interface PluginContext {
  readonly pluginId: string;
  setTile(update: TileUpdatePayload): void;
  switchPage(deviceId: string, pageId: string): void;
  getSettings(): Record<string, unknown>;
  /**
   * Saves the given fields; the others stay as they are. A field whose name starts with `_` is for the plugin only: the
   * editor neither gets nor changes it.
   */
  saveSettings(changes: Record<string, unknown>): void;
  /** A text of the catalogs in the app's language, for tiles. Log messages stay English. */
  readonly t: Translate;
  log(level: "info" | "warn" | "error", message: string): void;
}

export interface DeckPultPlugin {
  readonly manifest: PluginManifest;
  onStart?(ctx: PluginContext): void | Promise<void>;
  onStop?(): void | Promise<void>;
  onSettingsChanged?(ctx: PluginContext, settings: Record<string, unknown>): void | Promise<void>;
  onWillAppear?(ctx: PluginContext, ev: KeyActionEvent): void | Promise<void>;
  onWillDisappear?(ctx: PluginContext, ev: KeyActionEvent): void | Promise<void>;
  onKeyDown?(ctx: PluginContext, ev: KeyActionEvent): void | Promise<void>;
  onKeyUp?(ctx: PluginContext, ev: KeyActionEvent): void | Promise<void>;
  onKeyLong?(ctx: PluginContext, ev: KeyActionEvent): void | Promise<void>;
  onEncoder?(ctx: PluginContext, ev: EncoderActionEvent): void | Promise<void>;
}

/** Messages sent from host app -> plugin host over local WebSocket. */
export type HostToPluginMessage =
  | { event: "registered"; language?: string; devices: Array<{ deviceId: string; name: string }>; settings: Record<string, Record<string, unknown>> }
  | { event: "keyDown"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; params: Record<string, unknown> }
  | { event: "keyUp"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; params: Record<string, unknown> }
  | { event: "keyLong"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; params: Record<string, unknown> }
  | { event: "encoder"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; delta: number; layer: number; pressed: boolean; params: Record<string, unknown> }
  | { event: "willAppear"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; params: Record<string, unknown> }
  | { event: "willDisappear"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; params: Record<string, unknown> }
  | { event: "settingsChanged"; pluginId: string; settings: Record<string, unknown> };

/** Messages sent from plugin host -> host app over local WebSocket. */
export type PluginToHostMessage =
  | { event: "register"; token: string; plugins: PluginManifest[] }
  | ({ event: "setTile" } & TileUpdatePayload)
  | { event: "switchPage"; deviceId: string; pageId: string }
  | { event: "saveSettings"; pluginId: string; settings: Record<string, unknown> };
