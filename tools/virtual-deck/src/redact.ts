// Envelopes as JSON for logs, without secrets: WifiConfig.password and WifiConfig.link_key are never printed
// (docs/LINK.md, "Set-up"). Browser-safe.
import { toJson } from "@bufbuild/protobuf";
import { type Envelope, EnvelopeSchema } from "./gen/deckpult_pb.js";

export const REDACTED = "(redacted)";

export function envelopeForLog(envelope: Envelope): string {
  const json = toJson(EnvelopeSchema, envelope) as Record<string, unknown>;
  const config = json.wifiConfig as Record<string, unknown> | undefined;
  if (config) {
    if ("password" in config) config.password = REDACTED;
    if ("linkKey" in config) config.linkKey = REDACTED;
  }
  return JSON.stringify(json);
}
