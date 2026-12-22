// Matter controller on matter.js (D-066): adds devices that are already on the local network and switches them.
//
// The only file that knows matter.js. The build bundles it with the library into one file (`scripts/bundle-matter.mjs`),
// and the smart-home plugin loads that file only when Matter is used.
import "./matter-env.js";
import {
  Crypto,
  Entropy,
  Environment,
  fromJson,
  Logger,
  LogLevel,
  MemoryStorageDriver,
  Minutes,
  Network,
  ServerNode,
  StorageService,
  toJson,
  type ClientNode,
  type Endpoint,
  type SupportedStorageTypes,
} from "@matter/main";
import { BasicInformationClient } from "@matter/main/behaviors/basic-information";
import { BridgedDeviceBasicInformationClient } from "@matter/main/behaviors/bridged-device-basic-information";
import { ColorControlClient } from "@matter/main/behaviors/color-control";
import { LevelControlClient } from "@matter/main/behaviors/level-control";
import { OnOffClient } from "@matter/main/behaviors/on-off";
import { ControllerBehavior } from "@matter/main/node";
import { ManualPairingCodeCodec, QrPairingCodeCodec, VendorId } from "@matter/main/types";
import { hueToXy, xyToHue } from "./colour.js";
import type { MatterController, MatterControllerOptions, MatterDevice, MatterState } from "./matter.js";

type Store = Record<string, Record<string, SupportedStorageTypes>>;

const FABRIC_LABEL = "DeckPult";
const DISCOVERY_TIMEOUT = Minutes(1);
/** Changes that belong together are saved in one go. */
const SAVE_DELAY_MS = 2_000;

/** Keeps everything matter.js stores, the fabric's private keys among it, in one string that its owner puts away. */
class SettingsStorageDriver extends MemoryStorageDriver {
  constructor(data: string | undefined, private readonly changed: () => void) {
    super((data ? fromJson(data) : {}) as Store);
  }

  serialized(): string {
    return toJson(this.store as SupportedStorageTypes);
  }

  override set(contexts: string[], keyOrValues: string | Record<string, SupportedStorageTypes>, value?: SupportedStorageTypes) {
    super.set(contexts, keyOrValues, value);
    this.changed();
  }

  override delete(contexts: string[], key: string) {
    super.delete(contexts, key);
    this.changed();
  }

  override clearAll(contexts: string[]) {
    super.clearAll(contexts);
    this.changed();
  }
}

/** Reads the 11 or 21 digits under the QR code, or the text of the QR code itself (`MT:…`). */
function parsePairingCode(code: string) {
  const text = code.trim();
  const qr = /^MT:/i.test(text) ? QrPairingCodeCodec.decode(text.toUpperCase())[0] : undefined;
  const { passcode, vendorId, productId, ...rest } = qr ?? ManualPairingCodeCodec.decode(text.replace(/[\s-]/g, ""));
  return {
    passcode,
    // Without a discriminator every device in pairing mode nearby would be tried.
    ...("discriminator" in rest ? { longDiscriminator: rest.discriminator } : { shortDiscriminator: rest.shortDiscriminator! }),
    ...(vendorId === undefined ? {} : { vendorId: VendorId(vendorId) }),
    ...(productId === undefined ? {} : { productId }),
  };
}

const AT_ONCE = { transitionTime: 0, optionsMask: {}, optionsOverride: {} };

/** What says which light a lamp gives. A lamp has some of them; hue and saturation are optional even in colour lamps. */
const COLOUR_ATTRIBUTES = ["colorMode", "colorTemperatureMireds", "currentHue", "currentSaturation", "currentX", "currentY"] as const;
type ColourAttributes = Partial<Record<(typeof COLOUR_ATTRIBUTES)[number] | "colorTempPhysicalMinMireds" | "colorTempPhysicalMaxMireds", number | null>>;

/** Coldest and warmest white in mireds, or undefined for a lamp with one white. */
function whiteRange(c: ColourAttributes | undefined): [number, number] | undefined {
  if (typeof c?.colorTemperatureMireds !== "number") return undefined;
  const cold = c.colorTempPhysicalMinMireds || 153;
  const warm = c.colorTempPhysicalMaxMireds || 0;
  // Some lamps leave the limits at "anything": then the range that lamps commonly have.
  return warm > cold && warm < 1000 ? [cold, warm] : [153, 454];
}

function colourFrom(c: ColourAttributes | undefined): Pick<MatterState, "white" | "colour" | "coloured"> {
  if (!c) return {};
  const range = whiteRange(c);
  const byHue = typeof c.currentHue === "number";
  const byXy = typeof c.currentX === "number" && typeof c.currentY === "number";
  return {
    ...(range ? { white: Math.max(0, Math.min(100, Math.round(((range[1] - c.colorTemperatureMireds!) / (range[1] - range[0])) * 100))) } : {}),
    ...(byHue
      ? { colour: { hue: Math.round((c.currentHue! / 254) * 360) % 360, saturation: Math.round(((c.currentSaturation ?? 254) / 254) * 100) } }
      : byXy ? { colour: { hue: xyToHue(c.currentX! / 65536, c.currentY! / 65536), saturation: 100 } } : {}),
    coloured: (byHue || byXy) && c.colorMode !== 2,
  };
}

async function withTimeout<T>(work: Promise<T>, ms: number, what: string): Promise<T> {
  let timer: ReturnType<typeof setTimeout> | undefined;
  try {
    return await Promise.race([
      work,
      new Promise<never>((_, reject) => {
        timer = setTimeout(() => reject(new Error(`${what}: no answer from the device`)), ms);
      }),
    ]);
  } finally {
    clearTimeout(timer);
  }
}

export async function createMatterController(options: MatterControllerOptions): Promise<MatterController> {
  // Output goes to the system log, so only what is really wrong.
  Logger.level = LogLevel.ERROR;

  const commandTimeout = options.commandTimeoutMs ?? 10_000;
  let saveTimer: ReturnType<typeof setTimeout> | undefined;
  let saved = options.data;
  const save = () => {
    clearTimeout(saveTimer);
    saveTimer = undefined;
    const data = storage.serialized();
    if (data === saved) return;
    saved = data;
    options.save(data);
  };
  const storage = new SettingsStorageDriver(options.data, () => {
    saveTimer ??= setTimeout(save, SAVE_DELAY_MS);
  });

  // No parent environment for storage and network, so that nothing of matter.js falls back to files.
  const environment = new Environment("deckpult-matter");
  environment.set(Crypto, Environment.default.get(Crypto));
  environment.set(Entropy, Environment.default.get(Entropy));
  environment.set(Network, (options.network as Network | undefined) ?? Environment.default.get(Network));
  const storageService = environment.get(StorageService);
  storageService.registerDriver({
    id: "settings",
    create: () => {
      storage.initialize();
      return storage;
    },
  });
  storageService.defaultDriver = "settings";

  const server = await ServerNode.create(ServerNode.RootEndpoint.with(ControllerBehavior), {
    id: "controller",
    environment,
    commissioning: { enabled: false },
    // What devices report (a plug measures power every few seconds) is only a cache: rarely saved, and when we close.
    network: { clientCacheFlushInterval: Minutes(20) },
    controller: { adminFabricLabel: FABRIC_LABEL, ble: false },
  });

  const watched = new WeakSet<Endpoint>();

  function nodeName(node: ClientNode): string {
    const info = node.maybeStateOf(BasicInformationClient);
    return info?.nodeLabel || info?.productName || `Matter ${node.peerAddress?.nodeId ?? ""}`.trim();
  }

  function describe(node: ClientNode, endpoint: Endpoint): MatterDevice {
    const bridged = endpoint.maybeStateOf(BridgedDeviceBasicInformationClient)
      ?? endpoint.owner?.maybeStateOf(BridgedDeviceBasicInformationClient);
    return {
      nodeId: String(node.peerAddress!.nodeId),
      endpoint: endpoint.number,
      name: bridged?.nodeLabel || bridged?.productName || nodeName(node),
      dimmable: endpoint.behaviors.has(LevelControlClient),
    };
  }

  function switchable(node: ClientNode): Endpoint[] {
    return [...node.endpoints].filter((e) => e.number !== 0 && e.behaviors.has(OnOffClient));
  }

  /** A level of null: the device can dim, and does not know how bright it is. */
  function stateFrom(on: boolean, level: number | null | undefined, colour: ColourAttributes | undefined): MatterState {
    return { on, ...(level === undefined ? {} : { percent: Math.round(((level ?? 254) / 254) * 100) }), ...colourFrom(colour) };
  }

  const colourOf = (endpoint: Endpoint) => endpoint.maybeStateOf(ColorControlClient) as ColourAttributes | undefined;

  function known(endpoint: Endpoint): MatterState {
    return stateFrom(endpoint.stateOf(OnOffClient).onOff, endpoint.maybeStateOf(LevelControlClient)?.currentLevel, colourOf(endpoint));
  }

  /** Asks the device: what it last reported may be older than the command before. */
  async function ask(endpoint: Endpoint): Promise<MatterState> {
    const dimmable = endpoint.behaviors.has(LevelControlClient);
    const cached = colourOf(endpoint);
    // Only what this device has: asking for the rest is an error.
    const has = COLOUR_ATTRIBUTES.filter((a) => cached?.[a] !== undefined);
    const [onOff, level, colour] = await Promise.all([
      endpoint.getStateOf(OnOffClient, ["onOff"]),
      dimmable ? endpoint.getStateOf(LevelControlClient, ["currentLevel"]) : undefined,
      has.length ? endpoint.getStateOf(ColorControlClient, has as never) : undefined,
    ]);
    return stateFrom(onOff.onOff === true, level?.currentLevel, cached && { ...cached, ...(colour as ColourAttributes | undefined) });
  }

  /** Devices report changes made elsewhere, at a wall switch for example. */
  function watch(node: ClientNode) {
    for (const endpoint of switchable(node)) {
      if (watched.has(endpoint)) continue;
      watched.add(endpoint);
      const report = () => options.onChange?.(String(node.peerAddress?.nodeId), endpoint.number, known(endpoint));
      endpoint.eventsOf(OnOffClient).onOff$Changed.on(report);
      if (endpoint.behaviors.has(LevelControlClient)) endpoint.eventsOf(LevelControlClient).currentLevel$Changed.on(report);
      if (endpoint.behaviors.has(ColorControlClient)) {
        const events = endpoint.eventsOf(ColorControlClient) as unknown as Record<string, { on(f: () => void): void } | undefined>;
        for (const a of COLOUR_ATTRIBUTES) events[`${a}$Changed`]?.on(report);
      }
    }
  }

  function nodeFor(nodeId: string): ClientNode {
    const node = server.peers.commissioned.find((n) => String(n.peerAddress?.nodeId) === nodeId);
    if (!node) throw new Error("this Matter device was not added to DeckPult");
    return node;
  }

  function endpointFor(nodeId: string, endpoint: number): Endpoint {
    const node = nodeFor(nodeId);
    watch(node);
    const found = switchable(node).find((e) => e.number === endpoint);
    if (!found) throw new Error("this Matter device has nothing to switch at this endpoint");
    return found;
  }

  async function forget(node: ClientNode) {
    try {
      await withTimeout(node.decommission(), commandTimeout, "removing");
    } catch {
      // Gone or switched off: forget it here. It keeps our entry until it is reset.
      await node.delete();
    }
  }

  await server.start();
  server.peers.clusterInstalled(OnOffClient).on(() => {
    for (const node of server.peers.commissioned) watch(node);
  });
  for (const node of server.peers.commissioned) watch(node);

  return {
    devices: () => server.peers.commissioned.flatMap((node) => switchable(node).map((e) => describe(node, e))),

    state: (nodeId, endpoint) => known(endpointFor(nodeId, endpoint)),

    async commission(code) {
      let device: ReturnType<typeof parsePairingCode>;
      try {
        device = parsePairingCode(code);
      } catch {
        throw new Error("this is not a Matter pairing code"); // Without the code: the message goes to the log.
      }
      const node = await server.peers.commission({
        ...device,
        timeout: DISCOVERY_TIMEOUT,
        discoveryCapabilities: { onIpNetwork: true },
        // Checking the maker's certificate needs the CSA's list from the internet. Without it matter.js reports a
        // warning; an error means that the device contradicts itself.
        onAttestationFailure: (findings) => findings.every((f) => f.level !== "error"),
      });
      const added = switchable(node).map((e) => describe(node, e));
      // A sensor, say. Nobody could see it in the list, so it must not stay tied to DeckPult.
      if (added.length) watch(node);
      else await forget(node);
      save();
      return added;
    },

    async toggle(nodeId, endpoint) {
      const target = endpointFor(nodeId, endpoint);
      return withTimeout((async () => {
        await target.commandsOf(OnOffClient).toggle();
        return ask(target);
      })(), commandTimeout, "switching");
    },

    async setLevel(nodeId, endpoint, percent) {
      const target = endpointFor(nodeId, endpoint);
      const level = Math.max(1, Math.min(254, Math.round((percent / 100) * 254)));
      return withTimeout((async () => {
        if (percent <= 0) await target.commandsOf(OnOffClient).off();
        else {
          await target.commandsOf(LevelControlClient).moveToLevelWithOnOff({
            level, transitionTime: 0, optionsMask: {}, optionsOverride: {},
          });
        }
        return ask(target);
      })(), commandTimeout, "dimming");
    },

    async setOn(nodeId, endpoint, on) {
      const target = endpointFor(nodeId, endpoint);
      return withTimeout((async () => {
        await (on ? target.commandsOf(OnOffClient).on() : target.commandsOf(OnOffClient).off());
        return ask(target);
      })(), commandTimeout, "switching");
    },

    async setWhite(nodeId, endpoint, white) {
      const target = endpointFor(nodeId, endpoint);
      const range = whiteRange(colourOf(target));
      if (!range) throw new Error("this Matter device has one white only");
      const [cold, warm] = range;
      return withTimeout((async () => {
        await target.commandsOf(OnOffClient).on();
        await target.commandsOf(ColorControlClient).moveToColorTemperature({
          colorTemperatureMireds: Math.round(warm - ((warm - cold) * white) / 100), ...AT_ONCE,
        });
        return ask(target);
      })(), commandTimeout, "setting the white");
    },

    async setColour(nodeId, endpoint, hue) {
      const target = endpointFor(nodeId, endpoint);
      const has = colourOf(target);
      const commands = target.commandsOf(ColorControlClient);
      if (has?.currentHue === undefined && has?.currentX === undefined) throw new Error("this Matter device has no colours");
      return withTimeout((async () => {
        await target.commandsOf(OnOffClient).on();
        if (has.currentHue !== undefined) {
          await commands.moveToHueAndSaturation({ hue: Math.min(254, Math.round((hue / 360) * 254)), saturation: 254, ...AT_ONCE });
        } else {
          const [x, y] = hueToXy(hue);
          await commands.moveToColor({ colorX: Math.round(x * 65536), colorY: Math.round(y * 65536), ...AT_ONCE });
        }
        return ask(target);
      })(), commandTimeout, "setting the colour");
    },

    async remove(nodeId) {
      await forget(nodeFor(nodeId));
      save();
    },

    async close() {
      save(); // The host gives its plugins little time to stop.
      await server.close();
      save();
    },
  };
}
