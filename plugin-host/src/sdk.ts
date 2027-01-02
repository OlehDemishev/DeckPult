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
  /** Settings only: the editor has its own place for it (the lamp wizard) and leaves it out of the form. */
  managed?: boolean;
  /** Action parameters: for keys only. A dial turns this value itself, so its tile has no such parameter. */
  keyOnly?: boolean;
  /** Action parameters, `select`: more options from this setting, a JSON list of `{value, label}` the plugin keeps up to date. */
  optionsFrom?: string;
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

/**
 * Something a plugin waits on the user for, shown in the app (the menu bar panel) beside the keys that answer it. Texts
 * are final, in the app's language.
 */
export interface PluginRequest {
  /** Names this request in `answerRequest`. */
  id: string;
  /** What is asked, e.g. "Approve Bash". */
  title: string;
  /** Where it comes from, e.g. a project folder. May be empty. */
  source: string;
  /** The command, file or address it is about. May be empty. */
  detail: string;
  /** 1-based place of this request among those waiting, and how many wait. */
  position: number;
  count: number;
  /** When it answers itself (denied), from now. */
  expiresInMs: number;
}

/**
 * A question of an agent that waits on the computer (D-071). The app shows it on the decks. One with answers is answered in
 * Claude's window, if that session is in view there; one without answers is only shown, with a key that opens the agent.
 * The plugin takes it back when the session goes on.
 */
export interface PluginQuestion {
  /** At most 23 bytes. A changed question gets a new id. */
  id: string;
  agent: "claude" | "codex" | "antigravity";
  /** The agent's session id, as its hooks name it. */
  sessionId: string;
  /** The agent's name and the folder name of the session's project. */
  project: string;
  text: string;
  /**
   * None (shown only), or one or two in the order of Claude's buttons. `text` is for the deck. `label` is what the button says, or `action`
   * names a button of Claude's own; the other one is empty.
   */
  answers: Array<{ text: string; label: string; action: string }>;
}

/** What an app can do beyond the first version of these messages; it names them in `registered`. */
export type HostFeature = "questions";

export interface RequestAnswerEvent {
  requestId: string;
  verdict: "allow" | "deny";
}

export interface PluginContext {
  readonly pluginId: string;
  setTile(update: TileUpdatePayload): void;
  switchPage(deviceId: string, pageId: string): void;
  /**
   * Opens a page and keeps it open while the plugin waits for the user; `null` lets go, and the deck returns to the page it
   * showed before, as far as the app knows. The app lets go too when the plugin's connection ends.
   */
  holdPage(deviceId: string, pageId: string | null): void;
  /** Shows what waits on the user in the app, or (null) that nothing waits any more. */
  showRequest(request: PluginRequest | null): void;
  hostHas(feature: HostFeature): boolean;
  /** All questions that wait now, oldest first. For an app with `questions`. */
  showQuestions(questions: PluginQuestion[]): void;
  /** Opens the waiting question on this deck, whatever page it shows. */
  openQuestion(deviceId: string): void;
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
  /** The user answered the request shown with `showRequest` in the app. */
  onRequestAnswer?(ctx: PluginContext, ev: RequestAnswerEvent): void | Promise<void>;
}

/** Messages sent from host app -> plugin host over local WebSocket. */
export type HostToPluginMessage =
  | { event: "registered"; language?: string; features?: string[]; devices: Array<{ deviceId: string; name: string }>; settings: Record<string, Record<string, unknown>> }
  | { event: "keyDown"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; params: Record<string, unknown> }
  | { event: "keyUp"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; params: Record<string, unknown> }
  | { event: "keyLong"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; params: Record<string, unknown> }
  | { event: "encoder"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; delta: number; layer: number; pressed: boolean; params: Record<string, unknown> }
  | { event: "willAppear"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; params: Record<string, unknown> }
  | { event: "willDisappear"; deviceId: string; pageId: string; keyId: string; pluginId: string; actionId: string; params: Record<string, unknown> }
  | { event: "settingsChanged"; pluginId: string; settings: Record<string, unknown> }
  | { event: "answerRequest"; pluginId: string; requestId: string; verdict: "allow" | "deny" };

/** Messages sent from plugin host -> host app over local WebSocket. */
export type PluginToHostMessage =
  | { event: "register"; token: string; plugins: PluginManifest[] }
  | ({ event: "setTile" } & TileUpdatePayload)
  | { event: "switchPage"; deviceId: string; pageId: string }
  | { event: "holdPage"; deviceId: string; pageId: string | null }
  | { event: "saveSettings"; pluginId: string; settings: Record<string, unknown> }
  | { event: "request"; pluginId: string; request: PluginRequest | null }
  | { event: "questions"; pluginId: string; questions: PluginQuestion[] }
  | { event: "openQuestion"; pluginId: string; deviceId: string };
