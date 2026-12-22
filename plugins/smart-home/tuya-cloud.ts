// The key wizard's one visit to Tuya (D-067): reads the names and local keys of the user's own devices, once, when the
// user asks for it. Switching lamps never goes through the cloud, and the access data is not kept.
import { createHash, createHmac } from "node:crypto";

export const TUYA_REGIONS = {
  eu: "openapi.tuyaeu.com",
  "eu-west": "openapi-weaz.tuyaeu.com",
  us: "openapi.tuyaus.com",
  "us-east": "openapi-ueaz.tuyaus.com",
  in: "openapi.tuyain.com",
  cn: "openapi.tuyacn.com",
} as const;
export type TuyaRegion = keyof typeof TUYA_REGIONS;

export type CloudProblem = "wrong_access" | "no_permission" | "offline" | "refused";

export class TuyaCloudError extends Error {
  constructor(readonly problem: CloudProblem, readonly code?: number) {
    super(code === undefined ? problem : `${problem} (${code})`);
  }
}

export interface CloudDevice {
  id: string;
  name: string;
  localKey: string;
}

export interface CloudAccess {
  accessId: string;
  accessSecret: string;
  region: TuyaRegion;
}

export type Fetch = (url: string, init: { headers: Record<string, string>; signal: AbortSignal }) => Promise<{ json(): Promise<unknown> }>;

export function signRequest(access: CloudAccess, path: string, token: string, t: number): string {
  const request = ["GET", createHash("sha256").update("").digest("hex"), "", path].join("\n");
  return createHmac("sha256", access.accessSecret).update(access.accessId + token + t + request).digest("hex").toUpperCase();
}

export async function fetchTuyaKeys(access: CloudAccess, fetcher: Fetch = fetch, now: () => number = Date.now): Promise<CloudDevice[]> {
  /** `path` as it is signed: before URL encoding. */
  const get = async (path: string, token = "", url = path): Promise<Record<string, unknown>> => {
    const t = now();
    let answer: { success?: boolean; code?: number; result?: Record<string, unknown> };
    try {
      const response = await fetcher(`https://${TUYA_REGIONS[access.region]}${url}`, {
        headers: { client_id: access.accessId, sign: signRequest(access, path, token, t), t: String(t), sign_method: "HMAC-SHA256", ...(token ? { access_token: token } : {}) },
        signal: AbortSignal.timeout(15_000),
      });
      answer = (await response.json()) as typeof answer;
    } catch {
      throw new TuyaCloudError("offline"); // The cause may name the request, and with it the access data.
    }
    if (!answer.success || !answer.result) throw new TuyaCloudError(problemOf(answer.code), answer.code);
    return answer.result;
  };

  const token = String((await get("/v1.0/token?grant_type=1")).access_token ?? "");
  const found: CloudDevice[] = [];
  let next = "";
  for (let page = 0; page < 20; page++) {
    // The signature wants the parameters in alphabetical order.
    const devices = (key: string) => `/v1.0/iot-01/associated-users/devices?${key ? `last_row_key=${key}&` : ""}size=50`;
    const result = await get(devices(next), token, devices(encodeURIComponent(next)));
    for (const d of (Array.isArray(result.devices) ? result.devices : []) as Array<Record<string, unknown>>) {
      const localKey = String(d.local_key ?? "");
      if (typeof d.id === "string" && Buffer.byteLength(localKey) === 16) found.push({ id: d.id, name: String(d.name ?? d.id), localKey });
    }
    next = String(result.last_row_key ?? "");
    if (!result.has_more || !next) break;
  }
  return found;
}

function problemOf(code = 0): CloudProblem {
  if ([1004, 1005, 2009].includes(code)) return "wrong_access"; // Signature, secret or ID.
  if (code === 1106 || (code >= 28841000 && code < 28842000)) return "no_permission"; // Service not subscribed, or expired.
  return "refused";
}
