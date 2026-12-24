#!/usr/bin/env bash
# Runs the golden trace cases in tests/cases and compares them with
# tests/golden. Use --update to accept the current output as the new golden.
#
#   make test          run the checks
#   make golden        accept current output
#   RMVX_GAME_DIR=/path ./tests/run_tests.sh
set -u

cd "$(dirname "$0")/.."
GAME_DIR=${RMVX_GAME_DIR:-$(cd .. && pwd)}
BIN=build/rmvx
UPDATE=0
[ "${1:-}" = "--update" ] && UPDATE=1

if [ ! -x "$BIN" ] && [ ! -x "$BIN.exe" ]; then
    echo "error: $BIN is missing. Run 'make' first." >&2
    exit 2
fi
if [ ! -f "$GAME_DIR/System.rvdata" ]; then
    echo "skipped: no game data in $GAME_DIR (set RMVX_GAME_DIR to your own copy)"
    exit 0
fi

tmpdir=$(mktemp -d)
trap 'rm -rf "$tmpdir"' EXIT

pass=0
fail=0

for args_file in tests/cases/*.args; do
    name=$(basename "$args_file" .args)
    golden="tests/golden/$name.jsonl"
    actual="$tmpdir/$name.jsonl"
    args=()
    while IFS= read -r line; do
        [ -n "$line" ] && args+=("$line")
    done < "$args_file"

    "$BIN" "$GAME_DIR" --trace-json "$actual" --no-translation "${args[@]}" \
        >"$tmpdir/$name.log" 2>&1
    status=$?
    if [ $status -ne 0 ]; then
        echo "FAIL $name (exit $status)"
        tail -5 "$tmpdir/$name.log"
        fail=$((fail + 1))
        continue
    fi
    if [ ! -s "$actual" ]; then
        echo "FAIL $name (empty trace)"
        fail=$((fail + 1))
        continue
    fi

    if [ $UPDATE -eq 1 ]; then
        mkdir -p tests/golden
        cp "$actual" "$golden"
        echo "updated $name"
        pass=$((pass + 1))
        continue
    fi
    if [ ! -f "$golden" ]; then
        echo "FAIL $name (no golden file; run 'make golden')"
        fail=$((fail + 1))
        continue
    fi
    if diff -u "$golden" "$actual" >"$tmpdir/$name.diff"; then
        echo "ok   $name"
        pass=$((pass + 1))
    else
        echo "FAIL $name"
        head -40 "$tmpdir/$name.diff"
        fail=$((fail + 1))
    fi
done

echo "tests: $pass passed, $fail failed"
[ $fail -eq 0 ]
