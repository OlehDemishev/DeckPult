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
  sync: Sync;
}

export interface AppInfo {
  platform: "macos" | "windows";
  appVersion: string;
  language: "en" | "de" | "uk";
}

export interface Methods {
  "app.info": { params: Record<string, never>; result: AppInfo };
  "devices.list": { params: Record<string, never>; result: { devices: Device[]; selected: string | null } };
  "device.rename": { params: { deviceId: string; name: string }; result: Record<string, never> };
  "device.forget": { params: { deviceId: string }; result: Record<string, never> };
  "layout.get": { params: { deviceId: string }; result: { layout: LayoutDoc | null; sync: Sync } };
  "layout.save": { params: { deviceId: string; layout: LayoutDoc }; result: { layout: LayoutDoc } };
  "layout.send": { params: { deviceId: string }; result: Record<string, never> };
  "layout.resolve": { params: { deviceId: string; keep: "computer" | "deck" }; result: Record<string, never> };
  "icon.put": { params: { data: string }; result: { iconId: string } };
  "icon.get": { params: { iconId: string }; result: { data: string } };
}

export type Method = keyof Methods;

export interface Events {
  "devices.changed": { devices: Device[] };
  "device.select": { deviceId: string };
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
