#!/bin/sh
# Makes app-ios/DeckPultMobile.xcodeproj (needs XcodeGen: brew install xcodegen) and the usage texts iOS shows, from i18n/.
set -eu
cd "$(dirname "$0")/.."
python3 - <<'PY'
import json, pathlib
KEYS = {"NSCameraUsageDescription": "ios.camera", "NSLocalNetworkUsageDescription": "ios.local_network"}
for catalog in sorted(pathlib.Path("i18n").glob("*.json")):
    texts = json.loads(catalog.read_text("utf-8"))
    folder = pathlib.Path("app-ios/App") / f"{catalog.stem}.lproj"
    folder.mkdir(exist_ok=True)
    lines = [f"{key} = {json.dumps(texts[name], ensure_ascii=False)};\n" for key, name in KEYS.items()]
    (folder / "InfoPlist.strings").write_text("".join(lines), "utf-8")
PY
xcodegen generate --quiet --spec app-ios/project.yml
