"""Validate fixture JSON, rewrite it in canonical form and encode it to .pb.

Run through scripts/gen-proto.sh, which provides the pinned protobuf runtime and the generated Python module.
"""
import json
import pathlib
import sys

from google.protobuf import json_format

import deckpult_pb2

root = pathlib.Path(sys.argv[1])
names = set()
for src in sorted((root / "json").glob("*.json")):
    msg = json_format.Parse(src.read_text("utf-8"), deckpult_pb2.Envelope())
    body = msg.WhichOneof("body")
    assert body, f"{src.name}: no body"
    names.add(body)
    canonical = json_format.MessageToDict(msg)
    src.write_text(json.dumps(canonical, ensure_ascii=False, indent=2) + "\n", "utf-8")
    (root / "pb" / f"{src.stem}.pb").write_bytes(msg.SerializeToString(deterministic=True))

for stale in (root / "pb").glob("*.pb"):
    if not (root / "json" / f"{stale.stem}.json").exists():
        stale.unlink()

missing = {f.name for f in deckpult_pb2.Envelope.DESCRIPTOR.oneofs_by_name["body"].fields} - names
if missing:
    sys.exit(f"no fixture for: {', '.join(sorted(missing))}")
print(f"fixtures: {len(list((root / 'pb').glob('*.pb')))} messages, every Envelope body covered")
