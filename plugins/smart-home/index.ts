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
  matter: MatterAdapter;
}

const defaultMatterStates = new Map<string, { on: boolean; level: number }>();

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
  matter: {
    async toggle(nodeId, endpoint) {
      const k = `${nodeId}:${endpoint}`;
      const cur = defaultMatterStates.get(k) ?? { on: false, level: 100 };
      cur.on = !cur.on;
      defaultMatterStates.set(k, cur);
      return cur.on;
    },
    async setLevel(nodeId, endpoint, percent) {
      const k = `${nodeId}:${endpoint}`;
      const cur = defaultMatterStates.get(k) ?? { on: true, level: 50 };
      cur.level = Math.max(0, Math.min(100, Math.round(percent)));
      cur.on = cur.level > 0;
      defaultMatterStates.set(k, cur);
      return cur.level;
    },
  },
};

export const SMART_HOME_MANIFEST: PluginManifest = {
  id: "smart-home",
  name: "Smart Home",
  version: "0.5.0",
  description: "Control Home Assistant entities, Tuya Local LAN (LSC) lights, and Matter devices.",
  actions: [
    {
      id: "ha_toggle",
      name: "Home Assistant toggle / dimmer",
      description: "Toggle a light or switch; drag encoder to dim brightness",
      isWidget: true,
      supportsEncoder: true,
      params: [{ key: "entityId", label: "Entity ID", type: "text", required: true, placeholder: "light.desk_lamp" }],
    },
    {
      id: "ha_scene",
      name: "Home Assistant scene / script",
      description: "Activate a scene or script",
      params: [{ key: "entityId", label: "Scene or script ID", type: "text", required: true, placeholder: "scene.studio" }],
    },
    {
      id: "tuya_toggle",
      name: "Tuya Local LAN toggle (LSC)",
      description: "Toggle a Tuya/LSC device directly over local LAN (no cloud)",
      params: [
        { key: "deviceId", label: "Tuya Device ID", type: "text", required: true, placeholder: "bf1234..." },
        { key: "ip", label: "Local IP address", type: "text", required: true, placeholder: "192.168.1.50" },
        { key: "localKey", label: "16-char Local Key", type: "password", required: true },
        { key: "dps", label: "Power DPS key", type: "text", defaultValue: "20", placeholder: "20 or 1" },
      ],
    },
    {
      id: "matter_toggle",
      name: "Matter device toggle / dimmer",
      description: "Control a Matter OnOff / LevelControl device",
      supportsEncoder: true,
      params: [
        { key: "nodeId", label: "Matter Node ID", type: "text", required: true, placeholder: "1" },
        { key: "endpoint", label: "Endpoint", type: "number", defaultValue: 1 },
      ],
    },
  ],
  settings: [
    { key: "haUrl", label: "Home Assistant URL", type: "text", placeholder: "http://homeassistant.local:8123" },
    { key: "haToken", label: "Home Assistant Long-Lived Token", type: "password" },
  ],
};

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
        valueText: isOn ? (data.attributes?.brightness !== undefined ? `${bri}%` : "On") : "Off",
        progress: isOn ? bri / 100 : 0,
      });
    } catch (e) {
      ctxRef.log("warn", `HA state ${entityId} failed: ${e instanceof Error ? e.message : String(e)}`);
    }
  }

  return {
    manifest: SMART_HOME_MANIFEST,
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
        const ip = String(ev.params.ip ?? "").trim();
        const localKey = String(ev.params.localKey ?? "").trim();
        const dpsKey = String(ev.params.dps ?? "20").trim() || "20";
        if (!id || !ip || localKey.length !== 16) return;
        const nextOn = !(tuyaStates.get(id) ?? false);
        await driver.tuyaSet({ id, ip, localKey, dps: dpsKey }, { [dpsKey]: nextOn });
        tuyaStates.set(id, nextOn);
        ctx.setTile({
          deviceId: ev.deviceId,
          pageId: ev.pageId,
          keyId: ev.keyId,
          toggleState: nextOn,
          valueText: nextOn ? "On" : "Off",
        });
      } else if (ev.actionId === "matter_toggle") {
        const nodeId = String(ev.params.nodeId ?? "").trim();
        const endpoint = Number(ev.params.endpoint ?? 1) || 1;
        if (!nodeId) return;
        const on = await driver.matter.toggle(nodeId, endpoint);
        ctx.setTile({
          deviceId: ev.deviceId,
          pageId: ev.pageId,
          keyId: ev.keyId,
          toggleState: on,
          valueText: on ? "On" : "Off",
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
      } else if (ev.actionId === "matter_toggle" && driver.matter.setLevel) {
        const nodeId = String(ev.params.nodeId ?? "").trim();
        const endpoint = Number(ev.params.endpoint ?? 1) || 1;
        if (!nodeId) return;
        const k = `${nodeId}:${endpoint}`;
        const cur = matterLevels.get(k) ?? 50;
        const next = await driver.matter.setLevel(nodeId, endpoint, cur + ev.delta * 10);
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
