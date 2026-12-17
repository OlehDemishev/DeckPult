# tests/protocol-fixtures/
Golden messages that C++ (nanopb), Swift, C# and TypeScript must decode and re-encode to exactly the same bytes.

- `json/*.json` — the readable source, one `Envelope` each (canonical protobuf JSON). Edit or add files here.
- `pb/*.pb` — the encoded form, written by `scripts/gen-proto.sh`. Never edit by hand.

Every `Envelope` body needs at least one fixture; the generator fails otherwise. Update the fixtures in the same PR as any
change to `proto/deckpult.proto`.

What each implementation checks: decode `.pb` → encode → identical bytes. Implementations with a JSON codec (Swift, C#,
TypeScript) also check that `.json` parses to the same message as the `.pb`.
