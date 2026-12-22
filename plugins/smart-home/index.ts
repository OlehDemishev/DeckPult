// Smart Home plugin (D-066, D-067): Home Assistant REST, Tuya lamps on the local network (`tuya.ts`), and Matter (`matter.ts`).
import type { DeckPultPlugin, EncoderActionEvent, KeyActionEvent, PluginContext, PluginManifest } from "../../plugin-host/src/sdk.js";
import { MATTER_ACTION, MATTER_SETTINGS, MatterDevices, openMatterController, type OpenMatter } from "./matter.js";
import { isTuyaAction, localTuya, TUYA_ACTIONS, TUYA_SETTINGS, TuyaLamps, type TuyaDriver } from "./tuya.js";

// ---- Drivers & Adapters -------------------------------------------------------------------------------------------

export interface SmartHomeDriver {
  haFetch(baseUrl: string, token: string, path: string, method: "GET" | "POST", body?: unknown): Promise<unknown>;
  tuya: TuyaDriver;
  /** Called when Matter is first used: the library is large, and most people have no Matter devices. */
  openMatter: OpenMatter;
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
  tuya: localTuya,
  openMatter: openMatterController,
};

export const SMART_HOME_MANIFEST: PluginManifest = {
  id: "smart-home",
  name: "plugin.smart-home.name",
  version: "0.6.0",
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
    ...TUYA_ACTIONS,
    MATTER_ACTION,
  ],
  settings: [
    { key: "haUrl", label: "plugin.smart-home.setting.haUrl.label", type: "text", placeholder: "plugin.smart-home.setting.haUrl.placeholder" },
    { key: "haToken", label: "plugin.smart-home.setting.haToken.label", type: "password" },
    ...TUYA_SETTINGS,
    ...MATTER_SETTINGS,
  ],
};

const onOff = (ctx: PluginContext, on: boolean) => ctx.t(on ? "plugin.smart-home.tile.on" : "plugin.smart-home.tile.off");

export function createSmartHomePlugin(overrides: Partial<SmartHomeDriver> = {}): DeckPultPlugin {
  const driver: SmartHomeDriver = { ...defaultDriver, ...overrides };
  const watched = new Map<string, KeyActionEvent>();
  const haBrightness = new Map<string, number>();
  const matter = new MatterDevices(driver.openMatter);
  const tuya = new TuyaLamps(driver.tuya);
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

  return {
    manifest: SMART_HOME_MANIFEST,
    onStart(ctx) {
      ctxRef = ctx;
      timer = setInterval(() => {
        for (const ev of watched.values()) {
          if (ev.actionId === "ha_toggle") void refreshHaTile(ev);
        }
      }, 15_000);
      matter.start(ctx);
      tuya.start(ctx);
    },
    async onStop() {
      clearInterval(timer);
      tuya.stop();
      await matter.stop();
    },
    onSettingsChanged(ctx) {
      matter.settingsChanged(ctx);
      tuya.settingsChanged(ctx);
    },
    async onWillAppear(_ctx, ev) {
      watched.set(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`, ev);
      if (ev.actionId === "ha_toggle") await refreshHaTile(ev);
      else if (ev.actionId === MATTER_ACTION.id) await matter.appear(ev);
      else if (isTuyaAction(ev.actionId)) tuya.appear(ev);
    },
    onWillDisappear(_ctx, ev) {
      matter.disappear(ev);
      tuya.disappear(ev);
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
      } else if (isTuyaAction(ev.actionId)) {
        await tuya.press(ev);
      } else if (ev.actionId === MATTER_ACTION.id) {
        await matter.toggle(ev);
      }
    },
    async onEncoder(ctx, ev: EncoderActionEvent) {
      if (isTuyaAction(ev.actionId)) {
        // A tap on a dial switches; its own action is what turning does.
        await (ev.pressed ? tuya.press({ ...ev, actionId: ev.actionId === "tuya_all_off" ? ev.actionId : "tuya_toggle" }) : tuya.turn(ev));
        return;
      }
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
      } else if (ev.actionId === MATTER_ACTION.id) {
        await matter.turn(ev);
      }
    },
  };
}
