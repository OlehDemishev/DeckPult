// Timing rules of docs/LINK.md. Tests pass shorter values; the defaults are the specification's.

export interface LinkTiming {
  /** Host: Ping interval on a live session (rule 3). */
  pingIntervalMs: number;
  /** Both: drop a link on which nothing valid arrived for this long (rule 3). */
  idleTimeoutMs: number;
  /** USB host: repeat Ping{seq 1} this often until Hello arrives. */
  usbOpenPingMs: number;
  /** USB host: close the port when no valid Hello arrived within this time. */
  usbHelloTimeoutMs: number;
  /** Wi-Fi host: drop a connection that is not authenticated within this time. */
  wifiAuthTimeoutMs: number;
  /** Wi-Fi deck: reconnect back-off, first and largest delay. */
  wifiRetryMinMs: number;
  wifiRetryMaxMs: number;
}

export const LINK_TIMING: Readonly<LinkTiming> = Object.freeze({
  pingIntervalMs: 5_000,
  idleTimeoutMs: 15_000,
  usbOpenPingMs: 1_000,
  usbHelloTimeoutMs: 5_000,
  wifiAuthTimeoutMs: 5_000,
  wifiRetryMinMs: 1_000,
  wifiRetryMaxMs: 30_000,
});

/** Wi-Fi host: at most this many connections may be unauthenticated at once. */
export const MAX_UNAUTHENTICATED_WIFI = 8;

/** Rule 5: an encoded Envelope is at most this long. */
export const MAX_ENVELOPE_BYTES = 33_024;

export function linkTiming(overrides: Partial<LinkTiming> = {}): LinkTiming {
  return { ...LINK_TIMING, ...overrides };
}
