#!/bin/bash
# Usage: with-sim.sh "<sim options>" <binary> <openport args...>
# Starts the simulated cable, runs one openport command against it, stops it.
DIR="$(cd "$(dirname "$0")" && pwd)"
LINK="$(mktemp -p "${TMPDIR:-$DIR}" oplink.XXXXXX)"
: > "$LINK"
python3 -I "$DIR/opsim.py" "$LINK" $1 &
SIM=$!
for _ in $(seq 50); do [ -s "$LINK" ] && break; sleep 0.05; done
shift; BIN="$1"; shift
"$BIN" -p "$(cat "$LINK")" "$@"
RC=$?
kill $SIM 2>/dev/null; wait $SIM 2>/dev/null
rm -f "$LINK"
exit $RC
