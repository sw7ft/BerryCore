# OpenPort for BlackBerry Passport — User Manual

> **Version:** 1.2.0, QNX native (GCC 9.3, armle-v7)
> **Cable:** Tactrix OpenPort 2.0 (`0403:cc4d`), firmware 1.17.x
> **Host:** BlackBerry Passport with a USB OTG adapter
> **Vehicles:** CAN on OBD pins 6 and 14. Module table is for FCA (Jeep, Dodge, Ram, Chrysler)

## Contents

1. [What it does](#1-what-it-does)
2. [Hardware](#2-hardware)
3. [Install](#3-install)
4. [First run](#4-first-run)
5. [Commands](#5-commands)
6. [Transports: raw and iso](#6-transports-raw-and-iso)
7. [Reading the doctor verdict](#7-reading-the-doctor-verdict)
8. [CAN logs](#8-can-logs)
9. [UDS, registers and answers](#9-uds-registers-and-answers)
   - 9a. [Older Chrysler modules, and finding the gear](#9a-older-chrysler-modules-and-finding-the-gear)
10. [FCA module addresses](#10-fca-module-addresses)
11. [Pins](#11-pins)
12. [The catalog file](#12-the-catalog-file)
13. [Troubleshooting](#13-troubleshooting)
14. [Protocol reference](#14-protocol-reference)
15. [Build and test](#15-build-and-test)
16. [Safety](#16-safety)

---

## 1. What it does

`openport` talks to the cable over USB serial and reads from the vehicle. It needs no Windows driver and no J2534 DLL.

| Task | Command | Needs the vehicle |
|---|---|---|
| Check the cable | `identify`, `ports` | no |
| Find out what works and why | `doctor` | key ON |
| Battery and pin voltages | `voltage`, `pins` | key ON |
| Watch the CAN bus | `log` | key ON |
| Standard OBD-II: VIN, live values, codes | `obd` | key ON |
| Every OBD-II value the vehicle supports | `obd --all` | key ON |
| Talk to one module | `probe`, `ident`, `read-did` | key ON |
| Codes from one module, transmission included | `dtc` | key ON |
| A module's live data blocks | `blocks`, `poll`, `request` | key ON |
| Find which bus byte is the gear, the brake, a door | `watch` | key ON |
| Find the modules | `scan`, `discover` | key ON |
| Save everything | `catalog` | key ON |

It only reads. There is no command that writes a register, unlocks a module, clears codes or flashes. `request` and `poll` take a request typed by hand and refuse every service that is not a read.

The cable's firmware stays as it is. This is host software.

---

## 2. Hardware

```
Vehicle OBD socket  <->  OpenPort 2.0  <->  mini-USB cable  <->  OTG adapter  <->  Passport
```

| Rule | Why |
|---|---|
| The Passport is the USB host, so use an OTG adapter | The cable is a USB device |
| Take the microSD card out of the cable | With a card in, the cable logs on its own and ignores the host |
| Key ON (RUN) for anything that needs the vehicle | Most modules sleep with the key off |
| The engine may be off | Modules answer with the key ON alone |

| USB | Value |
|---|---|
| Vendor : product | `0403:cc4d` |
| Shows up as | `/dev/serusb1`, sometimes `/dev/serusb2` |
| Serial speed | 115200 8N1 |
| CAN speed, FCA | 500000 (the default) |

Two speeds are in play and they are not the same thing. 115200 is the link from the phone to the cable. 500000 is the vehicle bus, set with `-b`.

---

## 3. Install

With BerryCore:

```sh
qpkg install openport
```

From the tarball, on the phone:

```sh
tar xzf openport-passport-qnx8.tar.gz -C /
export PATH="/accounts/1000/shared/misc/bin:$PATH"
```

Optional, in `~/.profile`:

```sh
export OPENPORT_PORT=/dev/serusb1
```

Check:

```sh
openport --version      # openport 1.2.0
openport help
```

---

## 4. First run

On the bench, cable only:

```sh
openport ports
openport identify
```

`identify` prints the firmware line, for example `main code version : 1.17.4877`. If it does not, fix that before going to the vehicle. Try `-p /dev/serusb2`.

In the vehicle, key ON:

```sh
openport doctor
```

`doctor` runs every check in order and ends with a verdict. Do what the verdict says. Section 7 explains each one.

When `doctor` says diagnostics work:

```sh
openport obd
openport scan
openport probe
openport catalog -o /accounts/1000/shared/misc/openport-catalog.json
```

---

## 5. Commands

### Global options

They go before or after the command.

| Option | Meaning |
|---|---|
| `-p`, `--port PATH` | Serial device. Default: `$OPENPORT_PORT`, else the first one found |
| `-b`, `--baud RATE` | Vehicle CAN speed. Default 500000 |
| `-T`, `--transport MODE` | `auto`, `raw` or `iso`. Default `auto`. See section 6 |
| `-v`, `--verbose` | More detail on stderr |
| `--debug` | Every command sent and every byte received, on stderr |
| `--version` | Print the version |

Exit status: 0 success, 1 the check failed or nothing answered, 2 bad command line.

### `identify`

Opens the cable and prints its port and firmware. No vehicle needed.

### `ports`

Lists the serial devices it would try and whether each is there.

### `doctor [-d SEC]`

Checks cable, battery voltage, bus traffic, OBD-II, and UDS to the engine module over each transport.

- It listens at 500000, 250000 and 125000. Listening at a wrong speed is harmless.
- It sends only at a speed where it heard traffic, or at the speed you gave.
- `-d SEC` sets how long it listens at each speed. Default 3.

### `voltage [PIN]`

One pin, default 16 (battery). `voltage -p 8` still works; inside this command `-p` is the pin. Use `--port` for the serial device.

### `pins [--discover]`

Reads all 18 pin numbers and prints a table. `--discover` also tries 18–31. See section 11.

### `log [-d SEC] [-o FILE] [-i HEXID] [-q] [--iso15765]`

Listens to the bus. It sends nothing and does not acknowledge frames.

| Option | Meaning |
|---|---|
| `-d SEC` | Stop after SEC seconds. Default 60. `0` runs until Ctrl+C |
| `-o FILE` | Also write the frames to FILE |
| `-i HEXID` | Only this CAN id |
| `-q` | Print the summary only |
| `--iso15765` | The cable's ISO15765 channel, engine module answers only |

It ends with the number of frames, the number of different ids and the busiest ids.

### `obd [--all] [--no-dtc]`

Standard OBD-II over the functional address `7DF`.

- `--all` adds every value each module says it supports, decoded where the tool knows the formula, the calibration id, and pending and permanent codes.
- Each line of `--all` starts with the id of the module that answered, so engine and transmission values are told apart.

- Lists which modules answer (`7E8`–`7EF`).
- VIN, MIL lamp, engine speed, coolant temperature, road speed, module voltage.
- Stored trouble codes (mode 03). `--no-dtc` skips them.
- Every vehicle must answer these, a gateway included.

### `probe [-t TX] [-r RX]`

One module, default the engine module `7E0`/`7E8`.

1. Battery voltage.
2. UDS TesterPresent.
3. VIN `F190`, software version `F189`, software number `F188`, hardware number `F191`, serial `F18C`.

If the module is silent, it checks whether OBD-II answers and says which case you are in.

### `scan`

Sends TesterPresent to each address in section 10 and prints which answer and over which transport.

### `discover [--from HEX] [--to HEX]`

Sends TesterPresent to every request id in a range, default `700`–`7FF`, and prints which id answered and from where. About 15 seconds. Use it when a module is not in the table.

### `ident [-t TX] [-r RX]`

Everything a module says about itself: the UDS registers `F187`–`F195` and the KWP2000 identification options `1A 80`–`1A 9F`. Prints the ones that answer.

### `dtc [-t TX] [-r RX] [--all]`

Stored codes straight from one module.

- Tries UDS (`19 02 FF`), then KWP2000 (`18 02 FF 00`, `18 00 FF 00`).
- This reaches codes that never light the MIL and so never appear in `obd`. Transmission codes are the usual case.
- `--all` asks every address in section 10.
- Nothing is cleared.

### `blocks [-t TX] [-r RX] [-s 21|22|1A] [--from HEX] [--to HEX] [-o FILE]`

Reads every data block a module offers and prints each in hex and text.

- Default: KWP2000 service `21`, ids `00`–`FF`.
- `-s 22`: UDS registers, default `F100`–`F1FF`. Give `--from` and `--to` for another range.
- Live data lives here: gear, temperatures, pressures, speeds, switch states.
- The tool does not label the bytes. Section 9a shows how to find out which is which.

### `request <hex bytes> [-t TX] [-r RX]`

One request typed by hand, and its answer.

```sh
openport request 21 01 -t 7e1 -r 7e9
openport request 22F190
```

Only read services are accepted: `01 02 03 06 07 09 0A 12 13 17 18 19 1A 21 22 3E`. Anything else is refused before it is sent.

### `poll <hex bytes> [-t TX] [-r RX] [-n MS] [-d SEC]`

Repeats a request and prints a line each time the answer changes. A `*` marks each byte that moved.

```sh
openport poll 21 01 -t 7e1 -r 7e9
```

- `-n MS` time between requests, default 250.
- `-d SEC` stop after SEC seconds. Default: until Ctrl+C.

### `watch [-B SEC] [-d SEC] [-i HEXID]`

Finds the bus bytes that change when you do something. Listen only.

1. It learns for a few seconds which bytes change by themselves. Touch nothing.
2. It prints every other byte the moment it changes.
3. It ends with the bytes that took only a few values.

- `-B SEC` learning time, default 5.
- `-d SEC` watching time, default 30. `0` runs until Ctrl+C.
- `-i HEXID` only this id.

### `read-did <DID> [-t TX] [-r RX]`

Reads one register with UDS service `0x22`.

```sh
openport read-did F190
openport read-did F189 -t 620 -r 504
```

### `catalog [--full] [--discover] [-o FILE]`

Writes one JSON document with pins, bus traffic, OBD-II responders and VIN, and every module with its identification registers. See section 12.

| Option | Meaning |
|---|---|
| `--full` | Sweep `F100`–`F1FF` on every module that answers. Slow |
| `--discover` | Also try pin numbers 18–31 |
| `-o FILE` | Write to FILE. Progress goes to the screen |

### `help [topic]`

Topics: `log`, `probe`, `doctor`, `obd`, `dtc`, `ident`, `blocks`, `request`, `poll`, `watch`, `discover`, `pins`, `catalog`, `transport`.

---

## 6. Transports: raw and iso

A diagnostic request longer than one CAN frame needs ISO-TP: a length byte, and for long answers a "first frame", a "flow control" reply and "consecutive frames". Something has to do that work. There are two choices.

| | `-T raw` | `-T iso` |
|---|---|---|
| Cable channel | CAN (5) | ISO15765 (6) |
| Who builds the frames | this program | the cable firmware |
| Who sends flow control | this program | the cable firmware |
| Depends on the cable's flow-control filter | no | yes |
| Padding to 8 bytes | always | asked for with the pad flag |

`-T auto`, the default, tries `raw`, then `iso`, and keeps whichever answered for the rest of the run.

`raw` is tried first because it rests on the fewest assumptions about the firmware: it only needs "send this frame" and "give me frames with this id".

`doctor` tests both and tells you if only one works.

---

## 7. Reading the doctor verdict

| Verdict | Meaning | Do |
|---|---|---|
| diagnostics work | The engine module answers UDS | `scan`, `probe`, `catalog` |
| the bus works, OBD-II answers, UDS to 7E0 does not | A gateway passes emissions OBD and blocks module diagnostics. FCA from 2018 has a Security Gateway | Use `obd`. Run `scan` to see what still answers |
| the bus is alive but nothing answered a request | Listening works, sending does not reach a module | `openport --debug probe 2> probe.txt`, then try `-T raw` and `-T iso` by hand |
| no vehicle power on the OBD plug | Pin 16 reads under 6 V | Seat the plug, check the fuse |
| the bus is silent and nothing answered | Key off, or CAN is not on pins 6 and 14 | Key to RUN. If it was, capture the `--debug` trace |
| the phone is not talking to the cable | No firmware answer | `ports`, OTG adapter, microSD out, `-p /dev/serusb2` |

Lines above the verdict:

| Line | Reading |
|---|---|
| `Power` | 12.0–12.8 V key ON engine off. 13.5–14.7 V engine running or charger on. Under 11 V modules may sleep |
| `Listen ... silent` at every speed, but `OBD-II` answers | Typical of a gateway: the port carries no background traffic |
| `Listen` at a speed other than 500000 | Add `-b` with that speed to every command |
| `UDS ... answers over raw` only | Normal. `auto` already uses it |

---

## 8. CAN logs

One line per frame:

```text
[1234.567] ID 7e8  06 41 0d 00 00 00 00 00
 |          |      data bytes
 |          CAN id, hex
 timestamp from the cable, milliseconds
```

Common diagnostic ids:

| Id | Direction | Content |
|---|---|---|
| `7DF` | tester to all | OBD-II functional request |
| `7E0`–`7E7` | tester to one module | request |
| `7E8`–`7EF` | module to tester | answer |

Tips:

- Hundreds of frames a second at idle is normal.
- Compare key ON with key OFF to see which ids wake up.
- `-i` follows one id. `-q` gives only the count and the busiest ids.
- A warning about dropped messages means the bus was faster than the reader. Narrow it with `-i`.

---

## 9. UDS, registers and answers

| Service | Bytes | Used by |
|---|---|---|
| TesterPresent | `3E 00` | `probe`, `scan`, `doctor` |
| ReadDataByIdentifier | `22 hi lo` | `read-did`, `probe`, `catalog` |

Identification registers:

| DID | Content |
|---|---|
| `F187` | Spare part number |
| `F188` | ECU software number |
| `F189` | ECU software version |
| `F18A` | Supplier id |
| `F18B` | Manufacturing date |
| `F18C` | ECU serial number |
| `F190` | VIN |
| `F191` | ECU hardware number |
| `F192`–`F195` | Supplier hardware and software numbers and versions |

Negative answers (`7F <service> <code>`):

| Code | Meaning |
|---|---|
| `0x11` | Service not supported |
| `0x12` | Sub-function not supported |
| `0x13` | Wrong length |
| `0x22` | Conditions not correct |
| `0x31` | Request out of range: this module has no such register |
| `0x33` | Security access denied |
| `0x78` | Response pending. The tool waits for the real answer |
| `0x7E`, `0x7F` | Not supported in the current session |

A negative answer still proves the module is there. `scan` counts it as alive.

---

## 9a. Older Chrysler modules, and finding the gear

Chrysler vehicles of about 2010 and earlier often answer KWP2000 on CAN instead of UDS. The frames are the same; the services differ.

| Purpose | UDS | KWP2000 |
|---|---|---|
| Identification | `22 F1xx` | `1A 80`–`1A 9F` |
| Stored codes | `19 02 FF` | `18 02 FF 00` |
| Live data | `22 xxxx` | `21 xx` |
| Alive check | `3E 00` | `3E` |

- `ident`, `dtc` and `blocks` try the right one for you.
- On such a module `read-did` and the version lines of `probe` answer "service not supported". The module is still alive.
- The engine module may also run the transmission. Then `obd` lists one responder, `7E8`, and the transmission data is in the engine module's blocks.

Two ways to find the current gear. Neither needs a table.

**From the bus, sending nothing**

```sh
openport watch -B 5 -d 30
```

Engine running, foot on the brake. Wait for step 2, then move the shifter P, R, N, D, slowly. A byte that ends with four values is the shifter. Then:

```sh
openport log -i <id>
```

**From the module**

```sh
openport blocks -t 7e1 -r 7e9 -o /accounts/1000/shared/misc/tcm-blocks.txt
openport poll 21 01 -t 7e1 -r 7e9
```

Poll one block at a time and move the shifter. The byte with the `*` is the one. Do the same with a warm and a cold transmission for the temperature byte.

Use `-t 7e0 -r 7e8` if the transmission has no module of its own.

---

## 10. FCA module addresses

| Module | TX | RX |
|---|---|---|
| PCM (engine) | 7E0 | 7E8 |
| TCM (transmission) | 7E1 | 7E9 |
| ECU #3 | 7E2 | 7EA |
| ECU #4 | 7E3 | 7EB |
| BCM (FCA alt) | 620 | 504 |
| BCM (alt 2) | 740 | 748 |
| ABS (alt) | 760 | 768 |
| Cluster | 720 | 728 |
| Radio/AMP | 726 | 72E |

- The first four are the standard OBD-II addresses and are reliable.
- The rest are candidates. They differ by model and year, and no vehicle has all of them.
- Body modules often sit on a second, slower bus that the OBD socket does not expose on pins 6 and 14.
- For another address use `-t` and `-r` with `probe`, `ident`, `dtc`, `blocks`, `request`, `poll` and `read-did`.
- `discover` finds addresses that are not in this table.

---

## 11. Pins

OpenPort 2.0 numbers 18 pins, 0–17. It does not have 30.

| Pin | Name | Function | Voltage sense |
|---|---|---|---|
| 0 | AUX | 2.5 mm jack | no |
| 1, 3, 9, 11, 13 | OEM | programmable ground or voltage | no |
| 2, 10 | J1850 | J1850 bus + and − | no |
| 4, 5 | GND | chassis and signal ground | no |
| 6, 14 | CANH, CANL | CAN bus | no |
| 7, 15 | K, L | ISO 9141 lines | no |
| 8 | OEM8 | OBD pin 8 | yes |
| 12 | OEM12 | OBD pin 12, also the AUX tip | yes |
| 16 | VBATT | battery | yes |
| 17 | VADJ | internal adjustable rail | yes |

- `timeout` on a pin with no voltage sense is normal.
- 0 V on pin 8 or 12 means nothing is wired there on this vehicle.
- `denied` means the cable refused to read that pin.

---

## 12. The catalog file

```json
{
  "generated_at": 1797569716,
  "tool_version": "1.2.0",
  "port": "/dev/serusb1",
  "firmware": "main code version : 1.17.4877",
  "can_baud": 500000,
  "scan_mode": "known_dids",
  "pin_scan": "standard_0_17",
  "pin_map": "openport_2.0",
  "pin_count_standard": 18,
  "pins": [
    {"pin": 16, "name": "VBATT", "label": "OBD pin 16, battery +12V (ADC)", "adc": true,
     "mv": 14225, "volts": 14.225, "status": "ok"}
  ],
  "bus": {"listen_ms": 2000, "link": "ok", "frames": 409, "unique_ids": 5},
  "obd": {"responders": ["7E8", "7E9"], "transport": "raw", "vin": "..."},
  "modules": [
    {"name": "PCM (engine)", "tx": "7E0", "rx": "7E8", "link": "ok", "alive": true,
     "transport": "raw",
     "registers": [
       {"did": "F190", "status": "ok", "data_hex": "...", "data_ascii": "..."},
       {"did": "F187", "status": "nrc", "nrc": "0x31", "nrc_text": "request out of range"}
     ]}
  ],
  "modules_alive": 3
}
```

| Field | Values |
|---|---|
| `scan_mode` | `known_dids`, `full_f100_f1ff` |
| `pin_scan` | `standard_0_17`, `standard_plus_discover_0_31` |
| pin `status` | `ok`, `timeout`, `denied`, `io_error`, `unexpected` |
| module `link` | `ok`, `link_failed` (the cable refused the channel or filter) |
| register `status` | `ok`, `nrc`, `timeout`, `unexpected` |

With `--full`, registers that answer "out of range" are left out.

The file holds the VIN and serial numbers. Treat it as private.

---

## 13. Troubleshooting

| Symptom | Likely cause | Fix |
|---|---|---|
| `No firmware response` | Wrong device, no OTG power, microSD in the cable | `openport ports`, replug, `-p /dev/serusb2`, card out |
| `Attach (ata) failed` | Another program holds the cable | Close it. One host at a time |
| No `/dev/serusb*` at all | USB serial driver not running | Replug. Check `io-usb` and `devc-serusb` |
| `Channel open refused` | The cable rejected the speed or the flags | Check `-b`. Send the `--debug` trace |
| `scan`: 0 modules | See the `doctor` verdict | `openport doctor` |
| `obd` works, `probe` does not | Gateway | Section 7 |
| Only some modules answer | Others are not on this bus or use other addresses | Section 10 |
| `log` hears nothing | Key off, wrong speed, gateway | `doctor` tries three speeds |
| Dropped messages in `log` | Busy bus | `-i HEXID` |
| Permission denied on the device | QNX permissions | Run from a BerryCore shell with access to `/dev/serusb*` |

### Sending a trace

```sh
openport --debug -v probe 2> /accounts/1000/shared/misc/probe.txt
openport --debug -v doctor 2> /accounts/1000/shared/misc/doctor.txt
```

The trace shows each command (`TX cmd:`), each text reply (`RX text:`) and the raw bytes (`RX n bytes:`). It contains the VIN if the module answered.

---

## 14. Protocol reference

For whoever maintains the tool.

### Session

```text
\r\n\r\nati\r\n                    -> ari <firmware text>
ata\r\n                            -> aro
ato<ch> <flags> <baud> 0 <seq>\r\n -> aro <seq>
atf<ch> <type> <txflags> 4\r\n + mask(4) + pattern(4) [+ flow(4)]  -> arf ...
att<ch> <len> <txflags> <timeout_us> <seq>\r\n + data              -> packets
atr <pin>\r\n                      -> arr <pin> <millivolts>
atc<ch>\r\n                        -> aro
atz\r\n
```

| Item | Value |
|---|---|
| `<ch>` | ASCII digit of the J2534 protocol: `5` CAN, `6` ISO15765 |
| Connect flags | `0x800` both 11 and 29 bit ids, `0x10000000` listen only |
| Filter types | 1 pass, 2 block, 3 flow control |
| Transmit and filter flag | `0x40` pad ISO15765 frames to 8 bytes |
| Refusal | `are <code>` |

### Packets from the cable

```text
'a' 'r' <ch> <len> <type> <payload>         total length = len + 4
payload for CAN and ISO15765 = timestamp (4 bytes, big endian, microseconds) + data
```

| Type | Meaning |
|---|---|
| `0x00` | received message |
| `0x10` | transmit done |
| `0x20` | loopback of a sent message |
| `0x40`, `0x44` | end of a received message |
| `0x60` | end of a loopback |
| `0x80` | start of a received message (ISO15765 first frame) |
| `0xA0` | start of a loopback |

Message data:

| Channel | Data |
|---|---|
| CAN | 4-byte id, then up to 8 frame bytes |
| ISO15765 | 4-byte id, then the request or the complete answer. No length byte. The cable adds and removes it |

### Flow-control filter

In J2534 terms, and this order matters:

| Field | Engine module example |
|---|---|
| mask | `FF FF FF FF` |
| pattern | `00 00 07 E8`, the id the module answers on |
| flow control | `00 00 07 E0`, the id the tester sends on |

### What the 1.0 source got wrong

- It put an ISO-TP length byte into ISO15765 data and expected one back.
- It set pattern to the tester id and flow control to the module id.
- It sent with flags 0, so frames were not padded.

Any one of these gives "0 modules responded".

### Source

```text
src/serial.c     POSIX serial port
src/openport.c   AT commands, reply and packet parser, queues
src/uds.c        both transports, ISO-TP, module table
src/util.c       logging, clock, port detection
src/main.c       commands
src/cmd_more.inc more commands, included by main.c
```

Protocol knowledge comes from the public `@emdzej/j2534` TypeScript library and the J2534 standard.

---

## 15. Build and test

On `toolchain-bb10`:

```sh
cd /root/ports/openport
bash build-openport.sh
```

It writes to `dist/`:

- `openport-passport-qnx8.tar.gz`, unpacks at `/`
- `util-openport-1.2.0.zip`, for `qpkg`

Tests, on any Linux host with `gcc` and `python3`:

```sh
bash test/run-tests.sh
```

`test/opsim.py` is a simulated cable and vehicle on a pseudo terminal. The tests run every command against it, over both transports, with a normal vehicle, a gateway, key off, no power, a 250k bus and modules that insist on padded frames.

The simulator is a model built from the J2534 standard. It is not the real firmware. Passing the tests proves the framing and the logic. It does not replace a run on a vehicle.

---

## 16. Safety

- The tool reads. It has no write, security access, clear or flash service.
- `request` and `poll` refuse any service outside the read list in section 5.
- `log`, `watch` and the listening step of `doctor` send nothing at all.
- `blocks` and `discover` send many read requests in a row. Run them parked, not while driving.
- Every other vehicle command sends short read requests, as a scan tool does.
- Use it on vehicles you own or are allowed to diagnose.
- Do not operate the phone while driving. Start a log, then drive.

---

## Quick reference

```sh
openport identify                 # cable ok?
openport doctor                   # what works, and why
openport obd --all                # VIN, every supported value, codes
openport dtc --all                # codes from every module
openport watch                    # which bus byte is the gear
openport scan                     # modules
openport probe                    # engine module identity
openport read-did F190
openport pins
openport log -d 300 -o /accounts/1000/shared/misc/can.log
openport catalog -o /accounts/1000/shared/misc/openport-catalog.json
```

Manual on the device: `/accounts/1000/shared/misc/share/doc/openport/MANUAL.md`
