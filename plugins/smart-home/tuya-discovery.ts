// Finds Tuya devices on the local network. They announce themselves every few seconds; 3.5 devices also answer a call.
import { createSocket, type Socket } from "node:dgram";
import { networkInterfaces } from "node:os";
import { discoverMessage, readAnnouncement, type Announcement } from "./tuya-protocol.js";

export interface TuyaDiscovery {
  /** Calls 3.5 devices. The others announce themselves without it. */
  call(): void;
  close(): void;
}

export interface DiscoveryOptions {
  /** UDP ports to listen on; the last one is also where calls go. */
  ports?: number[];
  /** Own address → where its network listens. */
  networks?: () => Array<{ own: string; broadcast: string }>;
}

export function broadcastNetworks(): Array<{ own: string; broadcast: string }> {
  return Object.values(networkInterfaces()).flatMap((list) =>
    (list ?? []).flatMap((a) => {
      if (a.family !== "IPv4" || a.internal) return [];
      const mask = a.netmask.split(".").map(Number);
      return [{ own: a.address, broadcast: a.address.split(".").map((n, i) => (Number(n) | (~mask[i]! & 255)) & 255).join(".") }];
    }),
  );
}

export function discoverTuya(onFound: (a: Announcement) => void, onError: (code: string) => void, options: DiscoveryOptions = {}): TuyaDiscovery {
  const ports = options.ports ?? [6666, 6667, 7000];
  const sockets = ports.map((port) => {
    // Shared: another program on this computer may listen for the same devices.
    const socket: Socket = createSocket({ type: "udp4", reuseAddr: true });
    socket.on("error", (e: NodeJS.ErrnoException) => onError(e.code ?? "error"));
    socket.on("message", (message, from) => {
      const found = readAnnouncement(message);
      // The sender's address counts: a device may still name the address it had before.
      if (found) onFound({ ...found, ip: from.address });
    });
    socket.bind(port, () => socket.setBroadcast(true));
    return socket;
  });
  return {
    call() {
      for (const { own, broadcast } of (options.networks ?? broadcastNetworks)()) {
        sockets.at(-1)!.send(discoverMessage(own), ports.at(-1)!, broadcast, (e) => e && onError((e as NodeJS.ErrnoException).code ?? "error"));
      }
    },
    close() {
      for (const s of sockets) {
        try {
          s.close();
        } catch {
          // Never bound.
        }
      }
    },
  };
}
