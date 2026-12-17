#!/usr/bin/env python3
"""Check the UI string catalogs: same keys and {placeholders} everywhere, nothing empty, only allowed languages."""
import json
import pathlib
import re
import sys

ALLOWED = {"en", "de", "uk"}  # D-070: English source, German and Ukrainian in v1, never Russian

root = pathlib.Path(__file__).resolve().parent.parent / "i18n"
errors = []


def no_duplicates(pairs):
    keys = [k for k, _ in pairs]
    errors.extend(f"duplicate key {k}" for k in sorted({k for k in keys if keys.count(k) > 1}))
    return dict(pairs)


def placeholders(text):
    return sorted(re.findall(r"\{\w+\}", text))


catalogs = {p.stem: json.loads(p.read_text("utf-8"), object_pairs_hook=no_duplicates) for p in root.glob("*.json")}
if catalogs.keys() != ALLOWED:
    errors.append(f"languages are {sorted(catalogs)}, expected {sorted(ALLOWED)}")

source = catalogs.get("en", {})
for lang, catalog in sorted(catalogs.items()):
    errors.extend(f"{lang}: missing {k}" for k in sorted(source.keys() - catalog.keys()))
    errors.extend(f"{lang}: not in en.json: {k}" for k in sorted(catalog.keys() - source.keys()))
    for key, text in catalog.items():
        if not isinstance(text, str) or not text.strip():
            errors.append(f"{lang}: {key} is empty or not a string")
        elif key in source and placeholders(text) != placeholders(source[key]):
            errors.append(f"{lang}: {key} has different placeholders than en.json")

if errors:
    sys.exit("\n".join(errors))
print(f"i18n: {len(source)} keys in {len(catalogs)} languages")
