// Smart Home plugin (D-066, D-067). `home.ts` has the lamps of all sources and their tiles; `tuya.ts`, `matter.ts` and
// `home-assistant.ts` are the sources. Home Assistant scenes and other entities (`ha_…`) are here.
import type { DeckPultPlugin, EncoderActionEvent, KeyActionEvent, PluginContext, PluginManifest } from "../../plugin-host/src/sdk.js";
import { Home, HOME_ACTIONS, HOME_SETTINGS, homeEvent } from "./home.js";
import { HA_SETTINGS, HomeAssistantLamps, type HaFetch } from "./home-assistant.js";
import { MATTER_ACTION, MATTER_SETTINGS, MatterDevices, openMatterController, type OpenMatter } from "./matter.js";
import { localTuya, TUYA_SETTINGS, TuyaLamps, type TuyaDriver } from "./tuya.js";

// ---- Drivers & Adapters -------------------------------------------------------------------------------------------

export interface SmartHomeDriver {
  haFetch: HaFetch;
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
  version: "0.8.0",
  description: "plugin.smart-home.desc",
  actions: [
    ...HOME_ACTIONS,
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
    MATTER_ACTION,
  ],
  settings: [
    ...HOME_SETTINGS,
    ...HA_SETTINGS,
    ...TUYA_SETTINGS,
    ...MATTER_SETTINGS,
  ],
};

/** The id's first part goes into the address of the request, so nothing but an id may pass. */
const ENTITY_ID = /^[a-z0-9_]+\.[a-z0-9_]+$/;
const entityOf = (ev: KeyActionEvent | EncoderActionEvent) => {
  const id = String(ev.params.entityId ?? "").trim();
  return ENTITY_ID.test(id) ? id : "";
};

const onOff = (ctx: PluginContext, on: boolean) => ctx.t(on ? "plugin.smart-home.tile.on" : "plugin.smart-home.tile.off");

export function createSmartHomePlugin(overrides: Partial<SmartHomeDriver> = {}): DeckPultPlugin {
  const driver: SmartHomeDriver = { ...defaultDriver, ...overrides };
  const watched = new Map<string, KeyActionEvent>();
  const haBrightness = new Map<string, number>();
  const changed = (id?: string) => home.changed(id);
  const matter = new MatterDevices(driver.openMatter, changed);
  const tuya = new TuyaLamps(driver.tuya, changed);
  const ha = new HomeAssistantLamps((...a) => driver.haFetch(...a), changed);
  const home = new Home([tuya, matter, ha]);
  let ctxRef: PluginContext | null = null;
  let timer: ReturnType<typeof setInterval> | undefined;

  async function refreshHaTile(ev: KeyActionEvent) {
    if (!ctxRef) return;
    const settings = ctxRef.getSettings();
    const haUrl = String(settings.haUrl ?? "").trim();
    const haToken = String(settings.haToken ?? "").trim();
    const entityId = entityOf(ev);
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
      ha.start(ctx);
      home.start(ctx); // Last: from here on it shows what the sources tell.
    },
    async onStop() {
      clearInterval(timer);
      home.stop();
      tuya.stop();
      ha.stop();
      await matter.stop();
    },
    onSettingsChanged(ctx) {
      matter.settingsChanged(ctx);
      tuya.settingsChanged(ctx);
      ha.settingsChanged();
      home.settingsChanged(ctx);
    },
    async onWillAppear(_ctx, ev) {
      const lamp = homeEvent(ev);
      if (lamp) return home.appear(lamp);
      watched.set(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`, ev);
      if (ev.actionId === "ha_toggle") await refreshHaTile(ev);
      else if (ev.actionId === MATTER_ACTION.id) await matter.appear(ev);
    },
    onWillDisappear(_ctx, ev) {
      matter.disappear(ev);
      home.disappear(ev);
      watched.delete(`${ev.deviceId}/${ev.pageId}/${ev.keyId}`);
    },
    async onKeyDown(ctx, ev) {
      const lamp = homeEvent(ev);
      if (lamp) return home.press(lamp);
      const settings = ctx.getSettings();
      const haUrl = String(settings.haUrl ?? "").trim();
      const haToken = String(settings.haToken ?? "").trim();

      if (ev.actionId === "ha_toggle") {
        const entityId = entityOf(ev);
        if (!haUrl || !haToken || !entityId) return;
        const domain = entityId.split(".")[0];
        await driver.haFetch(haUrl, haToken, `/api/services/${domain}/toggle`, "POST", { entity_id: entityId });
        await refreshHaTile(ev);
      } else if (ev.actionId === "ha_scene") {
        const entityId = entityOf(ev);
        if (!haUrl || !haToken || !entityId) return;
        const domain = entityId.startsWith("script.") ? "script" : "scene";
        await driver.haFetch(haUrl, haToken, `/api/services/${domain}/turn_on`, "POST", { entity_id: entityId });
      } else if (ev.actionId === MATTER_ACTION.id) {
        await matter.toggle(ev);
      }
    },
    onKeyLong: (_ctx, ev) => home.hold(homeEvent(ev) ?? ev),
    onKeyUp: (_ctx, ev) => home.release(homeEvent(ev) ?? ev),
    async onEncoder(ctx, ev: EncoderActionEvent) {
      const lamp = homeEvent(ev);
      // A tap on a dial switches; its own action is what turning does. On the timer it starts or ends 30 minutes.
      if (lamp) return lamp.pressed ? home.press(lamp.actionId === "lamp_timer" ? lamp : { ...lamp, actionId: "lamp_toggle" }) : home.turn(lamp);
      if (ev.pressed) {
        await this.onKeyDown!(ctx, ev);
        return;
      }
      if (ev.actionId === "ha_toggle") {
        const settings = ctx.getSettings();
        const haUrl = String(settings.haUrl ?? "").trim();
        const haToken = String(settings.haToken ?? "").trim();
        const entityId = entityOf(ev);
        if (!haUrl || !haToken || !entityId) return;
        const cur = haBrightness.get(entityId) ?? 50;
        const next = Math.max(0, Math.min(100, cur + ev.delta * 5));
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
