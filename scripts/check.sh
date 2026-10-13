#!/bin/bash
# Builds and runs every check: the state, editor JSON, arp, value-text, chorus and chip tests, every factory preset
# rendered through the CLAP (fails on NaNs, clipping or silence), and the effect harnesses.
#   scripts/check.sh            (BUILD=build-dev scripts/check.sh to use another build tree)
# The editor's browser check is separate: node ui/dev/preview.mjs (needs Playwright).
set -euo pipefail
cd "$(dirname "$0")/.."
build="${BUILD:-build}"
out="${OUT:-$build/check}"
mkdir -p "$out"

echo "== build ($build)"
if [ ! -f "$build/build.ninja" ]; then cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release; fi
ninja -C "$build" 2>&1 | tail -1

fail=0
step() { local name="$1"; shift; if "$@" > "$out/$name.log" 2>&1; then echo "ok    $name"; else echo "FAIL  $name (see $out/$name.log)"; tail -5 "$out/$name.log"; fail=1; fi; }

step state "$build/wr-test-state"
step editor-json "$build/wr-test-editor"
step arp "$build/wr-test-arp"
step text "$build/wr-test-text"
step chorus "$build/wr-test-chorus"
step chips "$build/wr-test-chips"
step presets "$build/wr-render" --all --no-wav

echo "== effect harnesses"
clang++ -std=c++20 -O2 -Wall -Wextra -Isrc tools/fxtest_dyn.cpp -o "$out/fxtest_dyn"
clang++ -std=c++20 -O2 -Wall -Wextra -Isrc tools/fxtest_time.cpp -o "$out/fxtest_time"
step fx-dynamics "$out/fxtest_dyn" "$out"
step fx-time "$out/fxtest_time" "$out"

# the editor's dev table must match the plugin's
if ! "$build/wr-params" --dev | cmp -s - ui/dev/table.js; then
  echo "FAIL  ui/dev/table.js is stale: $build/wr-params --dev > ui/dev/table.js"
  fail=1
else
  echo "ok    ui/dev/table.js"
fi

if [ $fail -ne 0 ]; then echo "checks FAILED"; exit 1; fi
echo "all checks passed"
