#!/usr/bin/env bash
# Tony Hawk's Pro Skater 3 (Europe): default.xbe -> C, in src/recomp/gen. Usage: ./regen.sh [--disasm]
set -euo pipefail
H="$(cd "$(dirname "$0")" && pwd)"; X="$H/game_files/default.xbe"; O="$H/build/xr"; C="$H/config"; PY="${PYTHON:-python3}"
mkdir -p "$O" "$H/src/recomp/gen"; cd "$H/xboxrecomp"
SEEDS=(); [ -f "$C/seed_functions.json" ] && SEEDS=(--seed-functions "$C/seed_functions.json")
SPIN=(); [ -f "$C/spin_waits.json" ] && SPIN=(--spin-waits "$C/spin_waits.json")
if [ "${1:-}" = --disasm ] || [ ! -f "$O/disasm/functions.json" ]; then
  "$PY" -m tools.xbe_parser "$X" --json "$O/analysis.json" --quiet
  "$PY" -m tools.disasm "$X" --analysis-json "$O/analysis.json" "${SEEDS[@]}" -o "$O/disasm" -v > "$O/disasm.log" 2>&1
fi
"$PY" -m tools.func_id "$X" --functions "$O/disasm/functions.json" --strings "$O/disasm/strings.json" --xrefs "$O/disasm/xrefs.json" -o "$O/func_id" | tail -n 1
"$PY" -m tools.abi_analysis "$X" --functions "$O/disasm/functions.json" --identified "$O/func_id/identified_functions.json" --output-dir "$O/abi" | tail -n 1
"$PY" -m tools.recomp "$X" --all --split 250 --disasm-dir "$O/disasm" --func-id-dir "$O/func_id" --abi-dir "$O/abi" \
  --exclude-manual "$H/src/recomp_manual.c" "${SPIN[@]}" --gen-dir "$H/src/recomp/gen" -o "$O/recomp" > "$O/recomp.log" 2>&1 || { tail -n 25 "$O/recomp.log"; exit 1; }
grep -aE "unresolved|functions \(|Complete" "$O/recomp.log" || true
