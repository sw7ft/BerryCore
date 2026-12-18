#!/bin/bash
# Host build of openport, run against the simulated cable (test/opsim.py).
# Usage: bash test/run-tests.sh
set -u
DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(dirname "$DIR")"
OUT="$ROOT/build/host"
mkdir -p "$OUT"
export TMPDIR="$OUT"

${CC:-gcc} -O2 -Wall -Wextra -Werror -std=gnu99 -o "$OUT/openport" "$ROOT"/src/*.c || exit 1
BIN="$OUT/openport"
W="$DIR/with-sim.sh"
pass=0; fail=0

# check NAME "SIM OPTIONS" "EXPECTED REGEX" openport args...
check() {
	local name="$1" sim="$2" want="$3"; shift 3
	local out
	out="$("$W" "$sim" "$BIN" "$@" 2>&1)"
	if printf '%s\n' "$out" | grep -E -q -- "$want"; then
		pass=$((pass + 1)); printf 'ok    %s\n' "$name"
	else
		fail=$((fail + 1)); printf 'FAIL  %s\n      wanted: %s\n' "$name" "$want"
		printf '%s\n' "$out" | sed 's/^/      | /' | tail -12
	fi
}

check "identify"                 ""  "Firmware: main code version : 1.17.4877"  identify
check "voltage"                  ""  "Pin 16: 14225 mV"                         voltage
check "voltage -p 16 (1.0 form)" ""  "Pin 16: 14225 mV"                         voltage -p 16
check "voltage, pin without ADC" ""  "timeout"                                  voltage 3
check "pins"                     ""  "VBATT +14.225 V +ok"                      pins
check "pins: VADJ read"          ""  "VADJ +5.012 V +ok"                        pins
check "pins --discover"          ""  "none of pins 18-31"                       pins --discover
check "scan auto"                ""  "3 module\(s\) responded"                  scan
check "scan uses raw first"      ""  "PCM \(engine\) +7E0 +7E8 +OK \(raw\)"     scan
check "scan -T iso"              ""  "BCM \(FCA alt\) +620 +504 +OK \(iso\)"    -T iso scan
check "scan, padded frames only" "--require-pad" "3 module\(s\) responded"      scan
check "scan -T iso, padded only" "--require-pad" "3 module\(s\) responded"      scan -T iso
check "scan, key off"            "--key-off" "0 module\(s\) responded"          scan
check "probe raw: long VIN"      ""  "VIN: +1C4RJFBG5KC600123"                  probe -T raw
check "probe iso: long VIN"      ""  "VIN: +1C4RJFBG5KC600123"                  probe -T iso
check "probe: serial"            ""  "Serial: +TY0123456789"                    probe
check "probe other module"       ""  "SW ver: +68288001AD"                      probe -t 7e1 -r 7e9
check "probe behind gateway"     "--sgw" "OBD-II: +answered by 7E8 7E9"         probe
check "read-did"                 ""  "ASCII: +68312345AB"                       read-did F189
check "read-did out of range"    ""  "NRC 0x31 \(request out of range\)"        read-did 1234
check "read-did response pending" "" "DID F18B: 20 26 07 02"                    read-did F18B
check "read-did body module iso" ""  "ASCII: +68396573AE"                       read-did F189 -t 620 -r 504 -T iso
check "obd raw"                  ""  "Responders: 7E8 7E9"                      obd -T raw
check "obd VIN"                  ""  "VIN: +1C4RJFBG5KC600123"                  obd
check "obd live value"           ""  "Engine: +750 rpm"                         obd
check "obd stored code"          ""  "Stored code: P0300 \(from 7E8\)"          obd
check "obd iso"                  ""  "Coolant: +83 C"                           obd -T iso
check "obd behind gateway"       "--sgw" "VIN: +1C4RJFBG5KC600123"              obd
check "log summary"              ""  "6 different ids"                          log -d 1 -q
check "log one id"               ""  "1 different ids"                          log -d 1 -q -i 4a3
check "log line format"          ""  "^\[[0-9.]+\] ID 0f1  "                    log -d 1
check "log 1.0 options"          ""  "Captured [0-9]+ messages"                 log -d 1 --show-id -o "$OUT/can.log"
check "log, key off"             "--key-off" "Nothing was heard"                log -d 1
check "doctor normal"            ""  "Verdict: diagnostics work"                doctor -d 1
check "doctor both transports"   ""  "answers over iso"                         doctor -d 1
check "doctor gateway"           "--sgw" "OBD-II answers, UDS to 7E0 does not"  doctor -d 1
check "doctor key off"           "--key-off" "the bus is silent and nothing answered" doctor -d 1
check "doctor no power"          "--no-power" "no vehicle power on the OBD plug" doctor -d 1
check "doctor finds 250k bus"    "--bus-baud 250000" "Add .-b 250000."          doctor -d 1
check "doctor, cable never acks" "--no-ack" "Verdict: diagnostics work"         doctor -d 1
check "obd --all: values"        ""  "7E8  2F  Fuel level +50.2 %"              obd --all
check "obd --all: per module"    ""  "7E9  0D  Vehicle speed +0 km/h"           obd --all
check "obd --all: pending code"  ""  "Pending code: P0171"                      obd --all
check "obd --all: calibration"   ""  "Calibration \(7E8\): 05150990AC$"         obd --all
check "dtc UDS"                  ""  "P0300-00  confirmed"                      dtc
check "dtc KWP2000"              "--kwp" "P0732  \(status 0xa0\)"               dtc -t 7e1 -r 7e9
check "dtc KWP2000 over iso"     "--kwp" "P0700  \(status 0x20\)"               dtc -t 7e1 -r 7e9 -T iso
check "dtc --all"                "--kwp" "TCM \(transmission\) \(7E1/7E9\), KWP2000" dtc --all
check "dtc, silent module"       ""  "No answer from 7E2"                       dtc -t 7e2 -r 7ea
check "ident UDS"                ""  "22 F190  1C4RJFBG5KC600123"               ident
check "ident KWP2000"            "--kwp" "1A 87 +68059572AD"                    ident -t 7e1 -r 7e9
check "blocks KWP2000"           "--kwp" "21 30  35 34 35 52 46 45  \|545RFE\|" blocks -t 7e1 -r 7e9
check "blocks count"             "--kwp" "3 block\(s\) answered"                blocks -t 7e1 -r 7e9
check "blocks on a UDS module"   ""  "does not offer service 21"                blocks
check "blocks -s 22 range"       ""  "22 F190  31 43 34"                        blocks -s 22 --from F18C --to F191
check "request"                  "--kwp" "7E9 < 61 30 35 34 35 52 46 45"        request 21 30 -t 7e1 -r 7e9
check "request joined hex"       ""  "7E8 < 62 f1 89"                           request 22F189
check "request refuses a write"  ""  "service 2E is not a read service"         request 2E F1 90 01
check "request refuses clear"    ""  "service 14 is not a read service"         request 14 FF FF FF
check "request refuses session"  ""  "service 10 is not a read service"         request 10 03
check "poll shows the change"    "--kwp" "61 01 0[234]\* 5a"                     poll 21 01 -t 7e1 -r 7e9 -d 7 -n 200
check "poll refuses a write"     ""  "is not a read service"                    poll 2F 01 02
check "watch finds the shifter"  ""  "ID 3a0  byte 2  values: 01 02 03 04"      watch -B 2 -d 7
check "watch one id"             ""  "ID 3a0  byte 2: 01 -> 02"                 watch -B 2 -d 4 -i 3a0
check "watch, key off"           "--key-off" "Nothing was heard"                watch -B 1 -d 1
check "discover"                 ""  "620 +504 +TesterPresent OK"               discover --from 600 --to 7ff
check "discover default range"   ""  "2 module address\(es\) answered"          discover
check "option after command"     ""  "OK \(iso\)"                               scan --transport iso
check "bad option"               ""  "unknown option --nope"                    log --nope

# catalog must be valid JSON with the expected content
cat_check() {
	local name="$1" sim="$2" expr="$3"; shift 3
	if "$W" "$sim" "$BIN" catalog "$@" 2>/dev/null | python3 -I -c "
import json, sys
d = json.load(sys.stdin)
assert $expr, d
"; then pass=$((pass + 1)); printf 'ok    %s\n' "$name"
	else fail=$((fail + 1)); printf 'FAIL  %s\n' "$name"; fi
}
cat_check "catalog"           ""  "d['modules_alive'] == 3 and len(d['pins']) == 18 and d['pins'][16]['mv'] == 14225 and d['obd']['vin'] == '1C4RJFBG5KC600123' and d['bus']['frames'] > 100"
cat_check "catalog registers" ""  "[r for r in d['modules'][0]['registers'] if r['did'] == 'F190'][0]['data_ascii'] == '1C4RJFBG5KC600123'"
cat_check "catalog --full"    ""  "d['scan_mode'] == 'full_f100_f1ff' and len(d['modules'][0]['registers']) == 6 and len(d['pins']) == 32" --full --discover
cat_check "catalog key off"   "--key-off" "d['modules_alive'] == 0 and d['obd']['responders'] == [] and d['bus']['frames'] == 0"
cat_check "catalog gateway"   "--sgw" "d['modules_alive'] == 0 and d['obd']['responders'] == ['7E8', '7E9']"

echo
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
