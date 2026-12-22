// A simulated Matter device: a real matter.js device node with real cryptography, on a network that exists only in memory.
import "../src/matter-env.js";
import { Crypto, Entropy, Environment, Logger, LogLevel, MockStorageService, Network, NetworkSimulator, ServerNode } from "@matter/main";
import { DimmableLightDevice } from "@matter/main/devices/dimmable-light";
import { ContactSensorDevice } from "@matter/main/devices/contact-sensor";
import { ExtendedColorLightDevice } from "@matter/main/devices/extended-color-light";
import { ColorControlServer } from "@matter/main/behaviors/color-control";
import { OnOffPlugInUnitDevice } from "@matter/main/devices/on-off-plug-in-unit";

export function simulatedNetwork() {
  const simulator = new NetworkSimulator();
  return { deckpult: () => simulator.addHost(1) as object, device: (n: number) => simulator.addHost(100 + n) };
}

async function deviceNode(network: Network, name: string, discriminator: number) {
  Logger.level = LogLevel.ERROR;
  const environment = new Environment(name);
  environment.set(Crypto, Environment.default.get(Crypto));
  environment.set(Entropy, Environment.default.get(Entropy));
  environment.set(Network, network);
  new MockStorageService(environment);
  return ServerNode.create({
    id: name.replaceAll(" ", "-"),
    environment,
    commissioning: { passcode: 20202021, discriminator },
    basicInformation: { vendorName: "DeckPult test", productName: name, nodeLabel: name },
  });
}

/** Off the network at once; the device would wait long for a controller that is gone. */
const closing = (node: ServerNode) => () => Promise.race([node.close(), new Promise((r) => setTimeout(r, 300))]);

export async function simulatedSensor(network: Network) {
  const node = await deviceNode(network, "Door sensor", 900);
  await node.add(ContactSensorDevice, { id: "main" });
  await node.start();
  return { codes: node.state.commissioning.pairingCodes, fabrics: () => Object.keys(node.state.commissioning.fabrics).length, close: closing(node) };
}

export async function simulatedDevice(network: Network, name: string, type: "plug" | "lamp" = "plug", discriminator = 3840) {
  const node = await deviceNode(network, name, discriminator);
  const endpoint = type === "lamp" ? await node.add(DimmableLightDevice, { id: "main" }) : await node.add(OnOffPlugInUnitDevice, { id: "main" });
  await node.start();
  return {
    codes: node.state.commissioning.pairingCodes,
    isOn: () => endpoint.state.onOff.onOff,
    level: () => (endpoint.state as { levelControl?: { currentLevel: number | null } }).levelControl?.currentLevel,
    /** Someone uses the switch on the device. */
    press: (on: boolean) => (endpoint as typeof endpoint & { set(v: object): Promise<void> }).set({ onOff: { onOff: on } }),
    fabrics: () => Object.keys(node.state.commissioning.fabrics).length,
    close: closing(node),
  };
}

/** A colour lamp. Hue and saturation are optional in Matter; without them it takes colours as xy only. */
export async function simulatedColourLamp(network: Network, name: string, hueToo: boolean, discriminator = 3000) {
  const node = await deviceNode(network, name, discriminator);
  const colour = { colorTempPhysicalMinMireds: 153, colorTempPhysicalMaxMireds: 454, coupleColorTempToLevelMinMireds: 153, colorTemperatureMireds: 454, startUpColorTemperatureMireds: null, colorMode: 2, enhancedColorMode: 2 };
  const endpoint = hueToo
    ? await node.add(ExtendedColorLightDevice.with(ColorControlServer.with("HueSaturation", "Xy", "ColorTemperature")), { id: "main", colorControl: { ...colour, currentHue: 0, currentSaturation: 0 } } as never)
    : await node.add(ExtendedColorLightDevice, { id: "main", colorControl: colour } as never);
  await node.start();
  return {
    codes: node.state.commissioning.pairingCodes,
    colour: () => (endpoint.state as unknown as { colorControl: Record<string, number> }).colorControl,
    close: closing(node),
  };
}
