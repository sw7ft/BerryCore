# OpenPort for BlackBerry Passport

Read-only vehicle diagnostics with a **Tactrix OpenPort 2.0** cable, native on QNX / BerryCore.

| | |
|---|---|
| Version | 1.2.0 |
| Binary | `openport` (symlink: `openport-canlog`) |
| Manual | [`MANUAL.md`](MANUAL.md) |
| Changes | [`CHANGES.md`](CHANGES.md) |
| Packages | `openport-passport-qnx8.tar.gz`, `util-openport-1.2.0.zip` |

## Start

```sh
qpkg install openport        # or: tar xzf openport-passport-qnx8.tar.gz -C /

openport identify            # cable only, no car needed
openport doctor              # key ON, OBD connected: tells you what works and why
```

## Commands

| Command | Purpose | Vehicle |
|---|---|---|
| `identify` | Cable firmware and port | no |
| `ports` | List `/dev/ser*` candidates | no |
| `doctor` | Cable, power, bus, OBD-II, UDS, then a verdict | key ON |
| `voltage [PIN]` | One pin voltage, default 16 (battery) | key ON |
| `pins [--discover]` | Every measurable pin | key ON |
| `log` | Listen to the CAN bus, summary of ids | key ON |
| `obd [--all]` | OBD-II responders, VIN, live values, stored codes | key ON |
| `probe` | One module: TesterPresent, VIN, versions | key ON |
| `ident` | One module: every identification it offers | key ON |
| `dtc [--all]` | Stored codes from a module, UDS or KWP2000 | key ON |
| `blocks` | Every data block a module offers | key ON |
| `request`, `poll` | One read request by hand; repeat it and show changes | key ON |
| `watch` | Find the bus byte that changes: gear, brake, door | key ON |
| `discover` | Sweep for module addresses not in the table | key ON |
| `scan` | Which FCA module addresses answer | key ON |
| `read-did F190` | One UDS register | key ON |
| `catalog [--full]` | All of the above as JSON | key ON |

`openport help` lists them. `openport help <topic>` explains one.

## Hardware

Passport OTG adapter, USB-A, OpenPort mini-USB, OBD plug, vehicle with the key ON.
Take the microSD card out of the cable. The cable firmware is not touched.

## Build

On `toolchain-bb10`, in this directory:

```sh
bash build-openport.sh       # QNX binary, tarball and qpkg zip in dist/
bash test/run-tests.sh       # host build against the simulated cable
```

## Layout

```text
src/                 serial.c openport.c uds.c util.c main.c cmd_more.inc
test/opsim.py        simulated cable and vehicle
test/run-tests.sh    regression tests
build-openport.sh    cross-build and package
```
