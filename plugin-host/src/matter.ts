// What the smart-home plugin knows of a Matter controller. No matter.js here: `matter-controller.ts` is loaded when needed.

export interface MatterDevice {
  nodeId: string;
  endpoint: number;
  name: string;
  dimmable: boolean;
}

export interface MatterState {
  on: boolean;
  /** Brightness, 0 to 100; absent for a device that cannot dim. */
  percent?: number;
}

export interface MatterControllerOptions {
  /** What `save` got last time: the keys of DeckPult's fabric and what is known of its devices. Secret. */
  data?: string;
  save(data: string): void;
  onChange?(nodeId: string, endpoint: number, state: MatterState): void;
  /** How long a device may take to answer; 10 s if absent. */
  commandTimeoutMs?: number;
  /** Tests: a matter.js `Network`. */
  network?: object;
}

export interface MatterController {
  /** Everything that can be switched, one entry per endpoint. */
  devices(): MatterDevice[];
  /** Last known state; throws for a device that was not added. */
  state(nodeId: string, endpoint: number): MatterState;
  /** Adds a device that is on the local network and in pairing mode. One with nothing to switch is let go: empty list. */
  commission(pairingCode: string): Promise<MatterDevice[]>;
  /** Resolves with what the device says after the command. */
  toggle(nodeId: string, endpoint: number): Promise<MatterState>;
  /** 0 switches off, anything else switches on. */
  setLevel(nodeId: string, endpoint: number, percent: number): Promise<MatterState>;
  /** Also for a device that does not answer any more; that one has to be reset before it can be added again. */
  remove(nodeId: string): Promise<void>;
  close(): Promise<void>;
}
