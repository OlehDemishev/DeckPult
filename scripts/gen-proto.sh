#!/usr/bin/env bash
# Regenerate everything derived from proto/deckpult.proto: nanopb C, C#, Swift and the golden fixtures.
#   scripts/gen-proto.sh              all targets (Swift only on macOS)
#   scripts/gen-proto.sh --check      same, then fail if the committed output differs
# Tool versions are pinned here and in app-macos/Package.swift, so the output is reproducible.
set -euo pipefail
cd "$(dirname "$0")/.."

PROTOC=37.0           # C# and Swift; keep Google.Protobuf (NuGet) at 3.37.x
PROTOC_SHA_Darwin=98cdf5b2aabb6f02648b21e2940faca114997da183c758411000654990d60fce
PROTOC_SHA_Linux=afa8f4004b4c8f446c03359258f6819d57bf061e6a92d5d52b42949a28c6ba88
GRPCIO_TOOLS=1.86.1   # protoc for Python and nanopb
NANOPB=0.4.9.3        # keep in sync with firmware/src/proto/nanopb (vendored runtime)

tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
run() { uv run --quiet --no-project --python 3.13 --with "grpcio-tools==$GRPCIO_TOOLS" --with "nanopb==$NANOPB" "$@"; }

os=$(uname)
case "$os" in
  Darwin) asset=osx-universal_binary; sha=$PROTOC_SHA_Darwin ;;
  Linux)  asset=linux-x86_64;         sha=$PROTOC_SHA_Linux ;;
  *) echo "unsupported OS: $os" >&2; exit 1 ;;
esac
cache="${XDG_CACHE_HOME:-$HOME/.cache}/deckpult/protoc-$PROTOC"
if [[ ! -x "$cache/bin/protoc" ]]; then
  curl -fsSL -o "$tmp/protoc.zip" \
    "https://github.com/protocolbuffers/protobuf/releases/download/v$PROTOC/protoc-$PROTOC-$asset.zip"
  echo "$sha  $tmp/protoc.zip" | shasum -a 256 -c - >&2
  mkdir -p "$cache" && unzip -qo "$tmp/protoc.zip" -d "$cache"
fi
protoc="$cache/bin/protoc"

C_OUT=firmware/src/proto
CS_OUT=app-windows/src/DeckPult.Protocol/Generated
SWIFT_OUT=app-macos/Sources/DeckPultProtocol/Generated
mkdir -p "$C_OUT" "$CS_OUT" "$SWIFT_OUT" tests/protocol-fixtures/pb

run python -m grpc_tools.protoc -Iproto --python_out="$tmp" proto/deckpult.proto
"$protoc" -Iproto --csharp_out="$CS_OUT" proto/deckpult.proto
(cd proto && run nanopb_generator -q -D "../$C_OUT" deckpult.proto)
PYTHONPATH="$tmp" run python scripts/gen-fixtures.py tests/protocol-fixtures

if [[ "$os" == Darwin ]]; then
  swift build --package-path app-macos --product protoc-gen-swift -c release >&2
  plugin="$(swift build --package-path app-macos -c release --show-bin-path)/protoc-gen-swift"
  "$protoc" -Iproto --plugin=protoc-gen-swift="$plugin" \
    --swift_opt=Visibility=Public --swift_out="$SWIFT_OUT" proto/deckpult.proto
else
  echo "skipping Swift (needs macOS)" >&2
fi

if [[ "${1:-}" == --check ]]; then
  changes=$(git status --porcelain -- "$C_OUT" "$CS_OUT" "$SWIFT_OUT" tests/protocol-fixtures)
  if [[ -n "$changes" ]]; then
    echo "Generated files are out of date. Run scripts/gen-proto.sh and commit:" >&2
    echo "$changes" >&2
    exit 1
  fi
  echo "generated files are up to date"
fi
