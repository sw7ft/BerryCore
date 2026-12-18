# Changes

## 1.2.0 (2026-12-18)

Added, for older Chrysler modules and for transmission data

- `dtc`: stored codes straight from a module, by UDS (`19`) or KWP2000 (`18`).
  Reaches codes that never light the MIL. `--all` asks every table address.
- `ident`: UDS registers and KWP2000 identification options (`1A 80-9F`).
- `blocks`: sweep a module's data blocks, KWP2000 `21 00-FF` or a UDS `22` range.
- `request`: one request by hand. `poll`: repeat it and mark the bytes that change.
  Both refuse every service that is not a read.
- `watch`: learns which bus bytes change by themselves, then shows the ones that
  change when you act. Finds the shifter frame without a table.
- `discover`: sweep request ids for modules that are not in the table.
- `obd --all`: every value each module supports, about 45 decoded, with the id of
  the module that answered; calibration id; pending and permanent codes.
- Simulator: a KWP2000 transmission module, a shifter frame, more OBD-II values.
- Tests: 74.

## 1.1.0 (2026-12-18)

Rebuilt from the 1.0.0 source in `sw7ft/BerryCore` (`ports/openport`).
The 1.0 binary that shipped was built from a later source that is not in the
repository; it already had `pins`, `catalog` and a working session. "Fixed"
below is measured against the source.

Fixed

- UDS never got an answer. Three faults, each enough on its own:
  - The request went to the cable's ISO15765 channel with an ISO-TP length byte
    already in it. The cable adds its own, so the module received service `0x02`.
  - The answer was read as if it still had that length byte. A good answer
    (`7E 00`) was thrown away.
  - The flow-control filter had the two ids swapped. Answers from `7E8` did not
    pass it.
- Frames were sent short. They are now padded to 8 bytes.
- A session could not start: a successful write was taken for a failure.
- `voltage` printed the pin number as the voltage.
- A text reply such as `arf 1` was parsed as a binary packet and could swallow
  the data that followed it.
- Timeouts now use a real clock.
- Options are parsed the same way on QNX and Linux.

Added

- Two transports, `-T raw` and `-T iso`, and `-T auto` (default) which tries
  both and keeps the one that answers. `raw` does the ISO-TP framing here and
  does not depend on the cable's flow-control filter.
- `doctor`: checks cable, power, bus traffic, OBD-II and UDS, then says what is
  wrong.
- `obd`: OBD-II over `7DF`. Responders, VIN, live values, stored codes.
- `pins` and `catalog`, written again to match the 1.0 package's output.
  `catalog` now also records bus traffic and OBD-II responders.
- `log`: summary of the busiest ids, `-i` to follow one id, `-q` for summary only.
- Multi-frame answers, "response pending" (NRC 0x78), a negative answer counts
  as "module alive".
- `probe` also reads software number, hardware number and serial.
- Global options are accepted after the command too.
- A simulated cable and vehicle, and tests that run against it.

Unchanged

- Read only. No write, security access, clear or flash service.
- `-p`, `-b`, `-v`, `--debug`, `log -d -o --iso15765 --show-id`,
  `probe -t -r`, `read-did`, `voltage -p PIN` work as before.

## 1.0.0 (2026-07-02)

First port: identify, ports, voltage, probe, scan, read-did, log.
