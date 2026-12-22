#!/usr/bin/env bash
# Downloads the NES test material into testdata/nes/ (gitignored, never committed).
# Every source is pinned to a commit or release and checked by SHA-256. Anything
# already present is skipped. Downloaded files are only unpacked and read, never run.
#
# usage: scripts/fetch-nes-tests.sh
# needs: bash, curl, python3, bsdtar (or tar + 7z), shasum or sha256sum
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEST="$ROOT/testdata/nes"
UA="zxsim-test-fetch"

ROMS_REV=95d8f621ae55cee0d09b91519a8989ae0e64753b
ROMS_SHA=78aab1d5e5d1fb717fd4200c0525ec08a32e4c7e4094590cb6ace95a8ae81d7f
MAPPEREL_TAG=v0.02
MAPPEREL_SHA=70f85671e21f293599baebb662faeb06a4c04e9c9ceb283d96d4197f09e4ce7a
COIN_REV=df7b38b3cdd68c6af34c898960e18c58094d6a39
COIN_ROM_SHA=305fb9f55abd66c819ec1a81d2fc2c883d719c8bbeeb3cee50363ad41ec1e6ad
COIN_LICENSE_SHA=8efbc5e47dc6274caf8ef22a176e558140883416221cd5026c3da97ee150e4d7
COIN_README_SHA=d84a67921e507a85a8d5fde6582ea233e6571748311b61d3b3bd9963df29a896
VEC_REV=2f6980a2d95757486c7bee24355c360e40e2a224
VEC_SHA=9e4bfe685d2ec41d88db94c9c763f6f98f1f196613f4e58040cade6e89bba573  # over the sorted "sha256  xx.json" lines
VEC_LICENSE_SHA=5fb64d1f2e4d74fabc85c768e1f6ffa73b95dc93e217c55acfe7e4a89ba32b04
VEC_CASES=500

mkdir -p "$DEST"
TMP="$(mktemp -d "$DEST/.fetch.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
failed=0

sha256() {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum "$@"; else shasum -a 256 "$@"; fi
}

# fetch URL FILE SHA256
fetch() {
  local got
  curl -fsSL --retry 3 -A "$UA" -o "$2" "$1" || { echo "UNAVAILABLE: $1" >&2; return 1; }
  got="$(sha256 "$2" | cut -d' ' -f1)"
  [ "$got" = "$3" ] || { echo "SHA-256 MISMATCH: $1 (got $got, want $3)" >&2; return 1; }
}

# unpack ARCHIVE NEWDIR STRIP
unpack() {
  mkdir "$2"
  if command -v bsdtar >/dev/null 2>&1; then
    bsdtar -xf "$1" -C "$2" --strip-components "$3"
  elif [[ "$1" == *.7z ]]; then
    7z x -bd -o"$2" "$1" >/dev/null
  else
    tar -xf "$1" -C "$2" --strip-components "$3"
  fi
}

get_test_roms() {
  [ -f "$DEST/nes-test-roms/.rev-$ROMS_REV" ] && { echo "nes-test-roms: present"; return 0; }
  fetch "https://github.com/christopherpow/nes-test-roms/archive/$ROMS_REV.tar.gz" \
        "$TMP/roms.tar.gz" "$ROMS_SHA" || return 1
  unpack "$TMP/roms.tar.gz" "$TMP/roms" 1 || return 1
  touch "$TMP/roms/.rev-$ROMS_REV"
  rm -rf "$DEST/nes-test-roms"
  mv "$TMP/roms" "$DEST/nes-test-roms"
  echo "nes-test-roms: downloaded"
}

get_holy_mapperel() {
  [ -f "$DEST/holy-mapperel/.rev-$MAPPEREL_TAG" ] && { echo "holy-mapperel: present"; return 0; }
  fetch "https://github.com/pinobatch/holy-mapperel/releases/download/$MAPPEREL_TAG/holy-mapperel-bin-0.02.7z" \
        "$TMP/hm.7z" "$MAPPEREL_SHA" || return 1
  unpack "$TMP/hm.7z" "$TMP/hm" 0 || return 1
  touch "$TMP/hm/.rev-$MAPPEREL_TAG"
  rm -rf "$DEST/holy-mapperel"
  mv "$TMP/hm" "$DEST/holy-mapperel"
  echo "holy-mapperel: downloaded"
}

get_accuracycoin() {
  [ -f "$DEST/accuracycoin/.rev-$COIN_REV" ] && { echo "AccuracyCoin: present"; return 0; }
  local base="https://raw.githubusercontent.com/100thCoin/AccuracyCoin/$COIN_REV"
  mkdir "$TMP/coin"
  fetch "$base/AccuracyCoin.nes" "$TMP/coin/AccuracyCoin.nes" "$COIN_ROM_SHA" || return 1
  fetch "$base/LICENSE" "$TMP/coin/LICENSE" "$COIN_LICENSE_SHA" || return 1
  fetch "$base/README.md" "$TMP/coin/README.md" "$COIN_README_SHA" || return 1
  touch "$TMP/coin/.rev-$COIN_REV"
  rm -rf "$DEST/accuracycoin"
  mv "$TMP/coin" "$DEST/accuracycoin"
  echo "AccuracyCoin: downloaded"
}

get_cpu_vectors() {
  local out="$DEST/cpu-vectors" stamp=".rev-$VEC_REV-$VEC_CASES"
  if [ -f "$out/$stamp" ] && [ "$(ls "$out" | grep -c '^[0-9a-f][0-9a-f]\.bin$')" = 256 ]; then
    echo "CPU vectors: present"; return 0
  fi
  local base="https://raw.githubusercontent.com/SingleStepTests/65x02/$VEC_REV"
  mkdir "$TMP/json" "$TMP/vec"
  echo "CPU vectors: downloading 256 files (about 1.3 GB)..."
  local i
  for ((i = 0; i < 256; i++)); do printf '%02x\n' "$i"; done |
    xargs -P 6 -I{} curl -fsSL --retry 3 -A "$UA" -o "$TMP/json/{}.json" "$base/nes6502/v1/{}.json" ||
    { echo "UNAVAILABLE: $base/nes6502/v1" >&2; return 1; }
  local got
  got="$(cd "$TMP/json" && sha256 *.json | LC_ALL=C sort -k2 | sed 's/ \*/  /' | sha256 | cut -d' ' -f1)"
  [ "$got" = "$VEC_SHA" ] || { echo "SHA-256 MISMATCH: CPU vectors (got $got, want $VEC_SHA)" >&2; return 1; }
  fetch "$base/LICENSE" "$TMP/vec/LICENSE" "$VEC_LICENSE_SHA" || return 1
  echo "CPU vectors: converting (first $VEC_CASES cases per opcode)..."
  python3 -I "$ROOT/scripts/convert-nes-vectors.py" "$TMP/json" "$TMP/vec" "$VEC_CASES" || return 1
  rm -rf "$TMP/json"
  touch "$TMP/vec/$stamp"
  rm -rf "$out"
  mv "$TMP/vec" "$out"
  echo "CPU vectors: done"
}

get_test_roms     || failed=1
get_holy_mapperel || failed=1
get_accuracycoin  || failed=1
get_cpu_vectors   || failed=1

[ "$failed" = 0 ] && echo "NES test data ready in $DEST" || echo "Some NES test data is missing." >&2
exit "$failed"
