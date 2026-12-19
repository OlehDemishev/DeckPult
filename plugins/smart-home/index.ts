// Smart Home plugin (D-066, D-067): Home Assistant REST, Tuya Local LAN v3.3 (no cloud fallback), and Matter adapter.
import { createCipheriv, createDecipheriv } from "node:crypto";
import { createConnection } from "node:net";
import type { DeckPultPlugin, EncoderActionEvent, KeyActionEvent, PluginContext, PluginManifest } from "../../plugin-host/src/sdk.js";

// ---- Tuya Local LAN v3.3 Protocol (D-067: strictly local LAN, AES-128-ECB + CRC32) --------------------------------

const TUYA_PREFIX = 0x000055aa;
const TUYA_SUFFIX = 0x0000aa55;
export const TUYA_CMD_CONTROL = 0x07;
export const TUYA_CMD_DP_QUERY = 0x0a;

const CRC32_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[i] = c >>> 0;
  }
  return t;
})();

export function crc32(buf: Uint8Array): number {
  let c = 0xffffffff;
  for (let i = 0; i < buf.length; i++) c = CRC32_TABLE[(c ^ buf[i]!) & 0xff]! ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

export function tuyaEncrypt(plainJson: string, localKey: string): Buffer {
  const key = Buffer.from(localKey, "utf8");
  if (key.length !== 16) throw new Error("Tuya localKey must be exactly 16 ASCII bytes");
  const cipher = createCipheriv("aes-128-ecb", key, null);
  return Buffer.concat([cipher.update(Buffer.from(plainJson, "utf8")), cipher.final()]);
}

export function tuyaDecrypt(encrypted: Buffer, localKey: string): string {
  const key = Buffer.from(localKey, "utf8");
  if (key.length !== 16) throw new Error("Tuya localKey must be exactly 16 ASCII bytes");
  const decipher = createDecipheriv("aes-128-ecb", key, null);
  return Buffer.concat([decipher.update(encrypted), decipher.final()]).toString("utf8");
}

export function tuyaPackV33(seq: number, cmd: number, payloadJson: string, localKey: string): Buffer {
  const enc = tuyaEncrypt(payloadJson, localKey);
  const v33Header = cmd === TUYA_CMD_CONTROL ? Buffer.concat([Buffer.from("3.3"), Buffer.alloc(12)]) : Buffer.alloc(0);
  const body = Buffer.concat([v33Header, enc]);
  const frameLen = body.length + 8; // body + 4-byte CRC + 4-byte suffix
  const header = Buffer.alloc(16);
  header.writeUInt32BE(TUYA_PREFIX, 0);
  header.writeUInt32BE(seq >>> 0, 4);
  header.writeUInt32BE(cmd >>> 0, 8);
  header.writeUInt32BE(frameLen >>> 0, 12);
  const withoutCrc = Buffer.concat([header, body]);
  const tail = Buffer.alloc(8);
  tail.writeUInt32BE(crc32(withoutCrc), 0);
  tail.writeUInt32BE(TUYA_SUFFIX, 4);
  return Buffer.concat([withoutCrc, tail]);
}

export interface TuyaLanDevice {
  id: string;
  ip: string;
  localKey: string;
  dps?: string;
}

/** Tuya devices with their local keys. They are settings, not tile parameters: settings live in the Keychain. */
export function tuyaDevicesFromSettings(settings: Record<string, unknown>): TuyaLanDevice[] {
  const raw = String(settings.tuyaDevicesJson ?? "").trim();
  if (!raw) return [];
  let parsed: unknown;
  try {
    parsed = JSON.parse(raw);
  } catch {
    return [];
  }
  if (!Array.isArray(parsed)) return [];
  return parsed.flatMap((item: Record<string, unknown> | null) => {
    if (!item || typeof item !== "object") return [];
    const id = String(item.id ?? "").trim();
    const ip = String(item.ip ?? "").trim();
    const localKey = String(item.localKey ?? "").trim();
    if (!id || !ip || Buffer.byteLength(localKey) !== 16) return [];
    return [{ id, ip, localKey, dps: String(item.dps ?? "20").trim() || "20" }];
  });
}

export async function tuyaSendLocalDps(dev: TuyaLanDevice, dps: Record<string, unknown>, timeoutMs = 4000): Promise<void> {
  const payload = JSON.stringify({ devId: dev.id, gwId: dev.id, uid: dev.id, t: String(Math.floor(Date.now() / 1000)), dps });
  const frame = tuyaPackV33(1, TUYA_CMD_CONTROL, payload, dev.localKey);
  await new Promise<void>((resolve, reject) => {
    const socket = createConnection({ host: dev.ip, port: 6668 });
    const timer = setTimeout(() => {
      socket.destroy();
      reject(new Error(`Tuya LAN timeout (${dev.ip})`));
    }, timeoutMs);
    socket.on("error", (err) => {
      clearTimeout(timer);
      reject(err);
    });
    socket.on("connect", () => {
      socket.write(frame, () => {
        clearTimeout(timer);
        socket.end();
        resolve();
      });
    });
  });
}

// ---- Drivers & Adapters -------------------------------------------------------------------------------------------

export interface MatterAdapter {
  toggle(nodeId: string, endpoint: number): Promise<boolean>;
  setLevel?(nodeId: string, endpoint: number, percent: number): Promise<number>;
}

export interface SmartHomeDriver {
  haFetch(baseUrl: string, token: string, path: string, method: "GET" | "POST", body?: unknown): Promise<unknown>;
  tuyaSet(dev: TuyaLanDevice, dps: Record<string, unknown>): Promise<void>;
  /** Absent until a real Matter controller exists (D-066): then the plugin offers no Matter actions at all. */
  matter?: MatterAdapter;
}

const defaultDriver: SmartHomeDriver = {
  async haFetch(baseUrl, token, path, method, body) {
    const clean = baseUrl.replace(/\/+$/, "");
    const res = await fetch(`${clean}${path}`, {
      method,
      headers: {
        Authorization: `Bearer ${token}`,
        "Content-Type": "application/json",
      },
      ...(body !== undefined ? { body: JSON.stringify(body) } : {}),
    });
    if (!res.ok) throw new Error(`Home Assistant HTTP ${res.status}`);
    const text = await res.text();
    return text ? JSON.parse(text) : {};
  },
  tuyaSet: (dev, dps) => tuyaSendLocalDps(dev, dps),
};

export const SMART_HOME_MANIFEST: PluginManifest = {
  id: "smart-home",
  name: "plugin.smart-home.name",
  version: "0.5.0",
  description: "plugin.smart-home.desc",
  actions: [
    {
      id: "ha_toggle",
      name: "plugin.smart-home.action.ha_toggle.name",
      description: "plugin.smart-home.action.ha_toggle.desc",
      isWidget: true,
      supportsEncoder: true,
      params: [{ key: "entityId", label: "plugin.smart-home.action.ha_toggle.param.entityId.label", type: "text", required: true, placeholder: "plugin.smart-home.action.ha_toggle.param.entityId.placeholder" }],
    },
    {
      id: "ha_scene",
      name: "plugin.smart-home.action.ha_scene.name",
      description: "plugin.smart-home.action.ha_scene.desc",
      params: [{ key: "entityId", label: "plugin.smart-home.action.ha_scene.param.entityId.label", type: "text", required: true, placeholder: "plugin.smart-home.action.ha_scene.param.entityId.placeholder" }],
    },
    {
      id: "tuya_toggle",
      name: "plugin.smart-home.action.tuya_toggle.name",
      description: "plugin.smart-home.action.tuya_toggle.desc",
      params: [
        { key: "deviceId", label: "plugin.smart-home.action.tuya_toggle.param.deviceId.label", type: "text", required: true, placeholder: "plugin.smart-home.action.tuya_toggle.param.deviceId.placeholder" },
      ],
    },
    {
      id: "matter_toggle",
      name: "plugin.smart-home.action.matter_toggle.name",
      description: "plugin.smart-home.action.matter_toggle.desc",
      supportsEncoder: true,
      params: [
        { key: "nodeId", label: "plugin.smart-home.action.matter_toggle.param.nodeId.label", type: "text", required: true, placeholder: "plugin.smart-home.action.matter_toggle.param.nodeId.placeholder" },
        { key: "endpoint", label: "plugin.smart-home.action.matter_toggle.param.endpoint.label", type: "number", defaultValue: 1 },
      ],
    },
  ],
  settings: [
    { key: "haUrl", label: "plugin.smart-home.setting.haUrl.label", type: "text", placeholder: "plugin.smart-home.setting.haUrl.placeholder" },
    { key: "haToken", label: "plugin.smart-home.setting.haToken.label", type: "password" },
    {
      key: "tuyaDevicesJson",
      label: "plugin.smart-home.setting.tuyaDevicesJson.label",
      type: "textarea",
      placeholder: "plugin.smart-home.setting.tuyaDevicesJson.placeholder",
    },
  ],
};

const onOff = (ctx: PluginContext, on: boolean) => ctx.t(on ? "plugin.smart-home.tile.on" : "plugin.smart-home.tile.off");

export function createSmartHomePlugin(driver: SmartHomeDriver = defaultDriver): DeckPultPlugin {
  const watched = new Map<string, KeyActionEvent>();
  const tuyaStates = new Map<string, boolean>();
  const haBrightness = new Map<string, number>();
  const matterLevels = new Map<string, number>();
  let ctxRef: PluginContext | null = null;
  let timer: ReturnType<typeof setInterval> | undefined;

  async function refreshHaTile(ev: KeyActionEvent) {
    if (!ctxRef) return;
    const settings = ctxRef.getSettings();
    const haUrl = String(settings.haUrl ?? "").trim();
    const haToken = String(settings.haToken ?? "").trim();
    const entityId = String(ev.params.entityId ?? "").trim();
    if (!haUrl || !haToken || !entityId) return;
    try {
      const data = (await driver.haFetch(haUrl, haToken, `/api/states/${encodeURIComponent(entityId)}`, "GET")) as {
        state?: string;
        attributes?: { brightness?: number };
      };
      const isOn = data.state === "on";
      const bri = typeof data.attributes?.brightness === "number" ? Math.round((data.attributes.brightness / 255) * 100) : isOn ? 100 : 0;
      haBrightness.set(entityId, bri);
      ctxRef.setTile({
        deviceId: ev.deviceId,
        pageId: ev.pageId,
        keyId: ev.keyId,
        toggleState: isOn,
        valueText: isOn ? (data.attributes?.brightness !== undefined ? `${bri}%` : onOff(ctxRef, true)) : onOff(ctxRef, false),
        progress: isOn ? bri / 100 : 0,
      });
    } catch (e) {
      ctxRef.log("warn", `HA state ${entityId} failed: ${e instanceof Error ? e.message : String(e)}`);
    }
  }

  const matter = driver.matter;
  return {
    manifest: matter
      ? SMART_HOME_MANIFEST
      : { ...SMART_HOME_MANIFEST, actions: SMART_HOME_MANIFEST.actions.filter((a) => a.id !== "matter_toggle") },
    onStart(ctx) {
      ctxRef = ctx;
      timer = setInterval(() => {
        for (const ev of watched.values()) {
          if (ev.actionId === "ha_toggle") void refreshHaTile(ev);
        }
      }, 15_000);
    },
    onStop() {
      clearInterval(timer);
    },
    async onWillAppear(_ctx, ev) {
      watched.set(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`, ev);
      if (ev.actionId === "ha_toggle") await refreshHaTile(ev);
    },
    onWillDisappear(_ctx, ev) {
      watched.delete(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`);
    },
    async onKeyDown(ctx, ev) {
      const settings = ctx.getSettings();
      const haUrl = String(settings.haUrl ?? "").trim();
      const haToken = String(settings.haToken ?? "").trim();

      if (ev.actionId === "ha_toggle") {
        const entityId = String(ev.params.entityId ?? "").trim();
        if (!haUrl || !haToken || !entityId) return;
        const domain = entityId.split(".")[0] || "homeassistant";
        await driver.haFetch(haUrl, haToken, `/api/services/${domain}/toggle`, "POST", { entity_id: entityId });
        await refreshHaTile(ev);
      } else if (ev.actionId === "ha_scene") {
        const entityId = String(ev.params.entityId ?? "").trim();
        if (!haUrl || !haToken || !entityId) return;
        const domain = entityId.startsWith("script.") ? "script" : "scene";
        await driver.haFetch(haUrl, haToken, `/api/services/${domain}/turn_on`, "POST", { entity_id: entityId });
      } else if (ev.actionId === "tuya_toggle") {
        const id = String(ev.params.deviceId ?? "").trim();
        const dev = tuyaDevicesFromSettings(settings).find((d) => d.id === id);
        if (!dev) {
          ctx.log("warn", "the Tuya device of this tile is not in the plugin settings");
          return;
        }
        const nextOn = !(tuyaStates.get(id) ?? false);
        await driver.tuyaSet(dev, { [dev.dps ?? "20"]: nextOn });
        tuyaStates.set(id, nextOn);
        ctx.setTile({
          deviceId: ev.deviceId,
          pageId: ev.pageId,
          keyId: ev.keyId,
          toggleState: nextOn,
          valueText: onOff(ctx, nextOn),
        });
      } else if (ev.actionId === "matter_toggle" && matter) {
        const nodeId = String(ev.params.nodeId ?? "").trim();
        const endpoint = Number(ev.params.endpoint ?? 1) || 1;
        if (!nodeId) return;
        const on = await matter.toggle(nodeId, endpoint);
        ctx.setTile({
          deviceId: ev.deviceId,
          pageId: ev.pageId,
          keyId: ev.keyId,
          toggleState: on,
          valueText: onOff(ctx, on),
        });
      }
    },
    async onEncoder(ctx, ev: EncoderActionEvent) {
      if (ev.pressed) {
        await this.onKeyDown!(ctx, ev);
        return;
      }
      if (ev.actionId === "ha_toggle") {
        const settings = ctx.getSettings();
        const haUrl = String(settings.haUrl ?? "").trim();
        const haToken = String(settings.haToken ?? "").trim();
        const entityId = String(ev.params.entityId ?? "").trim();
        if (!haUrl || !haToken || !entityId) return;
        const cur = haBrightness.get(entityId) ?? 50;
        const next = Math.max(0, Math.min(100, cur + ev.delta * 10));
        haBrightness.set(entityId, next);
        await driver.haFetch(haUrl, haToken, `/api/services/light/turn_on`, "POST", {
          entity_id: entityId,
          brightness_pct: next,
        });
        ctx.setTile({
          deviceId: ev.deviceId,
          pageId: ev.pageId,
          keyId: ev.keyId,
          toggleState: next > 0,
          valueText: `${next}%`,
          progress: next / 100,
        });
      } else if (ev.actionId === "matter_toggle" && matter?.setLevel) {
        const nodeId = String(ev.params.nodeId ?? "").trim();
        const endpoint = Number(ev.params.endpoint ?? 1) || 1;
        if (!nodeId) return;
        const k = `${nodeId}:${endpoint}`;
        const cur = matterLevels.get(k) ?? 50;
        const next = await matter.setLevel(nodeId, endpoint, cur + ev.delta * 10);
        matterLevels.set(k, next);
        ctx.setTile({
          deviceId: ev.deviceId,
          pageId: ev.pageId,
          keyId: ev.keyId,
          toggleState: next > 0,
          valueText: `${next}%`,
          progress: next / 100,
        });
      }
    },
  };
}
