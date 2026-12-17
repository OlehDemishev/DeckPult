// Every golden message in tests/protocol-fixtures must round-trip byte-identically, and .json must equal .pb.
import { equals, fromBinary, fromJsonString, toBinary } from "@bufbuild/protobuf";
import { readdirSync, readFileSync } from "node:fs";
import { describe, expect, it } from "vitest";
import { EnvelopeSchema } from "../src/gen/deckpult_pb.js";

const dir = new URL("../../../tests/protocol-fixtures/", import.meta.url);
const names = readdirSync(new URL("pb/", dir))
  .filter((f) => f.endsWith(".pb"))
  .map((f) => f.slice(0, -3));

describe("protocol fixtures", () => {
  it("exist, with a .json for every .pb and the other way round", () => {
    expect(names.length).toBeGreaterThan(0);
    const json = readdirSync(new URL("json/", dir)).filter((f) => f.endsWith(".json")).map((f) => f.slice(0, -5));
    expect(json.sort()).toEqual([...names].sort());
  });

  it.each(names)("%s: decode .pb -> encode gives the same bytes; .json parses to the same message", (name) => {
    const bytes = new Uint8Array(readFileSync(new URL(`pb/${name}.pb`, dir)));
    const fromPb = fromBinary(EnvelopeSchema, bytes);
    expect(toBinary(EnvelopeSchema, fromPb)).toEqual(bytes);

    const fromJson = fromJsonString(EnvelopeSchema, readFileSync(new URL(`json/${name}.json`, dir), "utf8"));
    // protobuf-es keeps a JSON float (e.g. 0.73) at double precision; it becomes float32 on the wire, so compare
    // after one encode/decode pass.
    expect(equals(EnvelopeSchema, fromBinary(EnvelopeSchema, toBinary(EnvelopeSchema, fromJson)), fromPb)).toBe(true);
    expect(toBinary(EnvelopeSchema, fromJson)).toEqual(bytes);
  });
});
