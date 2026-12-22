#!/usr/bin/env bash
# Golden check: run zxrun over fixed scenarios (scripts/golden-scenarios.txt), SHA-256 every output.
#   scripts/golden.sh [--generate] [ZXRUN_BINARY]
#   scripts/golden.sh --nes [--generate] [NESRUN_BINARY]     the same for the NES
# Without --generate the hashes are compared with Tests/golden/golden.sha256 (exit 1 on a mismatch).
# With --generate that file is (re)written. ZXRUN_BINARY defaults to .build/release/zxrun (Swift,
# macOS) or the CMake build output. See Tests/golden/README.md.
set -u
cd "$(dirname "$0")/.."
GEN=0; NES=0; ZXRUN=""
for a in "$@"; do
  case "$a" in
    --generate) GEN=1 ;;
    --nes) NES=1 ;;
    *) ZXRUN="$a" ;;
  esac
done
# The runner, and its scenario list, hash list and output folder.
if [ $NES -eq 1 ]; then
  RUNNER=nesrun; DIR=nesrun; GOLDEN=Tests/golden/golden-nes.sha256
  SCEN=scripts/golden-nes-scenarios.txt; WORK=out/golden-nes
else
  RUNNER=zxrun; DIR=zxrun-cli; GOLDEN=Tests/golden/golden.sha256
  SCEN=scripts/golden-scenarios.txt; WORK=out/golden
fi
if [ -z "$ZXRUN" ]; then
  for c in .build/release/$RUNNER out/build/*/tools/$DIR/$RUNNER out/build/*/tools/$DIR/*/$RUNNER out/build/*/tools/$DIR/$RUNNER.exe; do
    [ -x "$c" ] && { ZXRUN="$c"; break; }
  done
fi
[ -n "$ZXRUN" ] && [ -e "$ZXRUN" ] || { echo "$RUNNER binary not found; pass it as an argument" >&2; exit 2; }
ZXRUN="$(cd "$(dirname "$ZXRUN")" && pwd)/$(basename "$ZXRUN")"
if command -v sha256sum >/dev/null 2>&1; then sha() { sha256sum "$1" | cut -d' ' -f1; }
else sha() { shasum -a 256 "$1" | cut -d' ' -f1; }; fi

rm -rf "$WORK"; mkdir -p "$WORK"
# PNGs are hashed by decoded pixels (encoder independent): need the pnghash helper
PNGHASH=""
for c in "$(dirname "$ZXRUN")/pnghash" "$(dirname "$ZXRUN")/pnghash.exe"; do [ -x "$c" ] && PNGHASH="$c" && break; done
if [ -z "$PNGHASH" ]; then
  PNGHASH="$WORK/pnghash"
  ${CXX:-c++} -std=c++17 -O1 -I third_party/stb scripts/pnghash.cpp -o "$PNGHASH" || { echo "cannot build scripts/pnghash.cpp" >&2; exit 2; }
fi
RESULT="$WORK/_result.txt"; : > "$RESULT"
SKIPPED="$WORK/_skipped.txt"; : > "$SKIPPED"

run_scenario() { # name, args...
  local name="$1"; shift
  local dir="$WORK/$name"
  mkdir -p "$dir"
  local args=()
  for a in "$@"; do args+=("${a//@OUT@/$dir}"); done
  "$ZXRUN" "${args[@]}" > "$dir/stdout.raw" 2> "$dir/stderr.txt"
  local rc=$?
  tr -d '\r' < "$dir/stdout.raw" | grep -Ev '^[0-9]+ frames in [0-9.]+s ' > "$dir/stdout.txt"
  rm -f "$dir/stdout.raw"
  [ -s "$dir/stderr.txt" ] || rm -f "$dir/stderr.txt"
  [ $rc -eq 0 ] || echo "warning: $name exited with $rc" >&2
  ( cd "$dir" && find . -type f ! -name '*.zxstate' ! -name '*.nesstate' | sed 's|^\./||' | LC_ALL=C sort ) | while IFS= read -r f; do
    case "$f" in
      *.png) "$PNGHASH" "$dir/$f" "$dir/$f.raw" || echo "warning: cannot decode $name/$f" >&2
             h="$(sha "$dir/$f.raw")"; rm -f "$dir/$f.raw" ;;
      *) h="$(sha "$dir/$f")" ;;
    esac
    echo "$name/$f  $h" >> "$RESULT"
  done
}

name=""; args=()
flush() {
  if [ -n "$name" ]; then
    echo "running $name" >&2
    run_scenario "$name" ${args[@]+"${args[@]}"}
  fi
}
skip=0
while IFS= read -r line || [ -n "$line" ]; do
  line="${line%$'\r'}"
  case "$line" in
    '#'*|'') continue ;;
    '['*']')
      flush; name="${line#[}"; name="${name%]}"; args=(); skip=0 ;;
    '?require '*)
      req="${line#\?require }"
      if [ ! -e "$req" ]; then echo "skipping $name (missing $req)" >&2; echo "$name" >> "$SKIPPED"; name=""; fi ;;
    *) [ -n "$name" ] && args+=("$line") ;;
  esac
done < "$SCEN"
flush

if [ $GEN -eq 1 ]; then
  cp "$RESULT" "$GOLDEN"
  echo "wrote $GOLDEN ($(wc -l < "$GOLDEN") entries)"
  exit 0
fi

[ -f "$GOLDEN" ] || { echo "$GOLDEN missing; run with --generate" >&2; exit 2; }
bad=0
while IFS= read -r l; do
  [ -z "$l" ] && continue
  key="${l%%  *}"; want="${l##*  }"
  scen="${key%%/*}"
  if grep -qx "$scen" "$SKIPPED"; then continue; fi
  got="$(grep -F "$key  " "$RESULT" | head -n1 | sed 's/.*  //')"
  if [ -z "$got" ]; then echo "MISSING  $key"; bad=$((bad+1))
  elif [ "$got" != "$want" ]; then echo "MISMATCH $key"; echo "   golden $want"; echo "   actual $got"; bad=$((bad+1)); fi
done < "$GOLDEN"
while IFS= read -r l; do
  key="${l%%  *}"
  grep -qF "$key  " "$GOLDEN" || { echo "EXTRA    $key (not in golden)"; bad=$((bad+1)); }
done < "$RESULT"
if [ $bad -eq 0 ]; then echo "golden: all hashes match"; exit 0; fi
echo "golden: $bad difference(s)"; exit 1
