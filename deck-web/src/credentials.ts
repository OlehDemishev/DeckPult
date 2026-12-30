// The deck's id and key. They come in the address after "#", which a browser never sends anywhere (D-091). They stay
// there, because a home screen icon opens the address and does not see what the browser stored.
import { isDeviceId, LINK_KEY_BYTES } from "../../tools/virtual-deck/src/link/wifi.js";

export interface Credentials {
  deviceId: string;
  linkKey: Uint8Array;
}

const STORAGE_KEY = "deckpult.deck";

export function parseCredentials(text: string): Credentials | null {
  const dot = text.indexOf(".");
  const deviceId = text.slice(0, dot);
  if (dot < 0 || !isDeviceId(deviceId)) return null;
  try {
    const raw = atob(text.slice(dot + 1).replaceAll("-", "+").replaceAll("_", "/"));
    const linkKey = Uint8Array.from(raw, (c) => c.charCodeAt(0));
    return linkKey.length === LINK_KEY_BYTES ? { deviceId, linkKey } : null;
  } catch {
    return null;
  }
}

/** From the address, else from the last visit. */
export function loadCredentials(hash: string, storage: Pick<Storage, "getItem" | "setItem">): Credentials | null {
  const given = hash.replace(/^#/, "");
  const found = parseCredentials(given);
  try {
    if (!found) return parseCredentials(storage.getItem(STORAGE_KEY) ?? "");
    storage.setItem(STORAGE_KEY, given);
  } catch {
    // A private window may store nothing; the address is enough.
  }
  return found;
}
