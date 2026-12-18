#!/usr/bin/env python3
"""
opsim: a stand-in for a Tactrix OpenPort 2.0 cable plugged into a vehicle.

It opens a pseudo terminal and speaks the cable's serial protocol on it, so
the openport tool can be run on a build machine with no cable and no car.

What it models
  cable    ati, ata, atz, ato, atc, atf, att, atr; text replies; binary packets
  ch 5     raw CAN: frames in, frames out, pass filters
  ch 6     ISO15765 as J2534 defines it: the cable adds and removes the ISO-TP
           framing; a flow-control filter is (mask, pattern = ECU id,
           flow control = tester id)
  vehicle  three ECUs with ISO-TP, OBD-II modes 01/03/09, UDS 3E and 22,
           and background traffic

This is a model built from the J2534 standard and the public @emdzej/j2534
sources. It is not the real firmware. A pass here proves the tool's framing
and logic, not behaviour on a vehicle.

Usage: opsim.py LINKFILE [--sgw] [--require-pad] [--key-off] [--no-power]
                         [--bus-baud N] [--no-ack] [--lenient] [--kwp]
--kwp makes the transmission module an older KWP2000-on-CAN module: no UDS
service 22 or 19, but 1A (identification), 18 (codes) and 21 (data blocks).
LINKFILE receives the path of the pseudo terminal to give to `openport -p`.
"""
import os
import pty
import select
import struct
import sys
import termios
import time
import tty

VIN = b"1C4RJFBG5KC600123"

FILTER_PASS, FILTER_BLOCK, FILTER_FLOW = 1, 2, 3
FLAG_SNIFF = 0x10000000
TXFLAG_PAD = 0x40


def opt(name):
    return name in sys.argv


def optval(name, default):
    if name in sys.argv:
        return sys.argv[sys.argv.index(name) + 1]
    return default


class Ecu:
    """One module: ISO-TP on top, a few services underneath."""

    def __init__(self, name, rx, tx, dids, obd, sim):
        self.name, self.rx, self.tx = name, rx, tx
        self.dids, self.obd, self.sim = dids, obd, sim
        self.pending_tx = None      # rest of a long answer, waiting for flow control
        self.pending_once = set()
        self.kwp = False

    def kwp_service(self, req):
        sid = req[0]
        if sid == 0x3E:
            return bytes([0x7E])
        if sid == 0x1A and len(req) == 2:
            table = {0x87: b"68059572AD", 0x90: VIN, 0x91: b"P05150756AC"}
            if req[1] in table:
                return bytes([0x5A, req[1]]) + table[req[1]]
            return bytes([0x7F, 0x1A, 0x12])
        if sid == 0x18 and len(req) == 4:
            if req[1] != 0x02:
                return bytes([0x7F, 0x18, 0x12])
            return bytes([0x58, 0x02, 0x07, 0x00, 0x20, 0x07, 0x32, 0xA0])
        if sid == 0x21 and len(req) == 2:
            gear = self.sim.gear()
            table = {
                0x01: bytes([gear, 0x5A, 0x02, 0xEE, 0x00, 0x00, 0x13, 0x88, 0x01, 0x00]),
                0x02: bytes([0x41, 0x35]),
                0x30: b"545RFE",
            }
            if req[1] in table:
                return bytes([0x61, req[1]]) + table[req[1]]
            return bytes([0x7F, 0x21, 0x31])
        return bytes([0x7F, sid, 0x11])

    def service(self, req):
        sid = req[0]
        if self.kwp and not self.sim.sgw and sid not in (0x01, 0x03, 0x07, 0x09, 0x0A):
            return self.kwp_service(req)
        if sid == 0x19 and not self.sim.sgw and self.name == "PCM":
            if len(req) == 3 and req[1] == 0x02:
                return bytes([0x59, 0x02, 0xFF, 0x03, 0x00, 0x00, 0x09, 0x01, 0x71, 0x00, 0x04])
            return bytes([0x7F, 0x19, 0x12])
        if sid == 0x3E and not self.sim.sgw:
            return bytes([0x7E, req[1] if len(req) > 1 else 0])
        if sid == 0x22 and not self.sim.sgw:
            if len(req) != 3:
                return bytes([0x7F, 0x22, 0x13])
            did = (req[1] << 8) | req[2]
            if did == 0xF18B and did not in self.pending_once:
                self.pending_once.add(did)
                self.sim.later(0.3, lambda: self.respond(bytes([0x62, 0xF1, 0x8B]) + b"\x20\x26\x07\x02"))
                return bytes([0x7F, 0x22, 0x78])
            if did in self.dids:
                return bytes([0x62, req[1], req[2]]) + self.dids[did]
            return bytes([0x7F, 0x22, 0x31])
        if self.obd:
            if sid == 0x01 and len(req) == 2:
                table = {
                    0x00: b"\x88\x18\x80\x01",   # 01 05 0C 0D 11, more at 20
                    0x01: b"\x81\x07\x65\x04",
                    0x05: b"\x7B",
                    0x0C: b"\x0B\xB8",
                    0x0D: b"\x00",
                    0x11: b"\x33",
                    0x20: b"\x00\x02\x00\x01",   # 2F, more at 40
                    0x2F: b"\x80",
                    0x40: b"\x44\x00\x00\x00",   # 42 46
                    0x42: b"\x37\x7A",
                    0x46: b"\x3C",
                }
                if self.name != "PCM" and req[1] == 0x00:
                    return bytes([0x41, 0x00]) + b"\x00\x08\x00\x00"   # 0D only
                if req[1] in table and (self.name == "PCM" or req[1] in (0x00, 0x0D)):
                    return bytes([0x41, req[1]]) + table[req[1]]
                return None
            if sid == 0x09 and len(req) == 2 and req[1] == 0x02 and self.name == "PCM":
                return bytes([0x49, 0x02, 0x01]) + VIN
            if sid == 0x03 and self.name == "PCM":
                return bytes([0x43, 0x01, 0x03, 0x00])
            if sid == 0x07 and self.name == "PCM":
                return bytes([0x47, 0x01, 0x01, 0x71])
            if sid == 0x0A and self.name == "PCM":
                return bytes([0x4A, 0x00])
            if sid == 0x09 and len(req) == 2 and req[1] == 0x04 and self.name == "PCM":
                return bytes([0x49, 0x04, 0x01]) + b"05150990AC\x00\x00\x00\x00\x00\x00"
        if self.sim.sgw:
            return None
        return bytes([0x7F, sid, 0x11])

    def respond(self, payload):
        if len(payload) <= 7:
            self.sim.ecu_frame(self.tx, bytes([len(payload)]) + payload)
            return
        first = bytes([0x10 | (len(payload) >> 8), len(payload) & 0xFF]) + payload[:6]
        self.pending_tx = payload[6:]
        self.sim.ecu_frame(self.tx, first)

    def on_frame(self, can_id, data, functional):
        if self.sim.require_pad and len(data) < 8:
            return
        if not data:
            return
        pci = data[0] >> 4
        if pci == 0:
            n = data[0] & 0x0F
            if n == 0 or n > len(data) - 1:
                return
            resp = self.service(bytes(data[1:1 + n]))
            if resp is None:
                return
            if functional and resp[0] == 0x7F:
                return      # no negative answers to functional requests
            self.respond(resp)
        elif pci == 3 and self.pending_tx is not None and not functional:
            rest, sn = self.pending_tx, 1
            self.pending_tx = None
            while rest:
                self.sim.ecu_frame(self.tx, bytes([0x20 | (sn & 0x0F)]) + rest[:7])
                rest, sn = rest[7:], sn + 1


class Sim:
    def __init__(self):
        self.sgw = opt("--sgw")
        self.require_pad = opt("--require-pad")
        self.key_off = opt("--key-off")
        self.no_power = opt("--no-power")
        self.no_ack = opt("--no-ack")
        self.lenient = opt("--lenient")
        self.bus_baud = int(optval("--bus-baud", "500000"))

        self.master, slave = pty.openpty()
        tty.setraw(slave)
        attrs = termios.tcgetattr(slave)
        attrs[3] &= ~termios.ECHO
        termios.tcsetattr(slave, termios.TCSANOW, attrs)
        with open(sys.argv[1], "w") as f:
            f.write(os.ttyname(slave))
        self.slave = slave

        self.buf = b""
        self.channel = None
        self.flags = 0
        self.baud = 0
        self.filters = []
        self.timers = []
        self.t0 = time.time()
        self.next_bg = 0.0
        self.iso_rx = {}     # ECU id -> [expected, bytearray]
        self.log = []

        pcm = {0xF190: VIN, 0xF189: b"68312345AB", 0xF188: b"05150990AC",
               0xF191: b"68277145AA", 0xF18C: b"TY0123456789"}
        tcm = {0xF190: VIN, 0xF189: b"68288001AD"}
        bcm = {0xF190: VIN, 0xF189: b"68396573AE", 0xF187: b"68396573"}
        self.ecus = [
            Ecu("PCM", 0x7E0, 0x7E8, pcm, True, self),
            Ecu("TCM", 0x7E1, 0x7E9, tcm, True, self),
            Ecu("BCM", 0x620, 0x504, bcm, False, self),
        ]
        self.ecus[1].kwp = opt("--kwp")
        self.gear_t0 = None

    # ----- output to the tool -----
    def write(self, data):
        os.write(self.master, data)

    def text(self, s):
        self.write(s.encode() + b"\r\n")

    def ts(self):
        return int((time.time() - self.t0) * 1e6) & 0xFFFFFFFF

    def packet(self, ptype, data):
        payload = struct.pack(">I", self.ts()) + data
        ch = 0x30 + self.channel
        self.write(bytes([0x61, 0x72, ch, len(payload) + 1, ptype]) + payload)

    def later(self, delay, fn):
        self.timers.append((time.time() + delay, fn))

    def gear(self):
        """Shifter: Park for 4 s after the first channel opens, then R, N, D, 1.5 s each."""
        if self.gear_t0 is None:
            return 0x01
        t = time.time() - self.gear_t0 - 4.0
        if t < 0:
            return 0x01
        return [0x02, 0x03, 0x04][min(2, int(t / 1.5))]

    # ----- vehicle side -----
    def bus_ok(self):
        return self.channel is not None and self.baud == self.bus_baud and not self.key_off and not self.no_power

    def tester_frame(self, can_id, data):
        """A frame the cable puts on the wire."""
        if not self.bus_ok() or (self.flags & FLAG_SNIFF):
            return
        self.log.append(("tx", can_id, bytes(data)))
        for e in self.ecus:
            if can_id == e.rx:
                e.on_frame(can_id, data, False)
            elif can_id == 0x7DF and e.obd:
                e.on_frame(can_id, data, True)

    def ecu_frame(self, can_id, data):
        """A frame an ECU puts on the wire. Modules pad to 8 bytes."""
        data = bytes(data) + b"\x00" * (8 - len(data))
        self.frame_to_cable(can_id, data)

    def match(self, can_id, kinds):
        idb = struct.pack(">I", can_id)
        for f in self.filters:
            if f["type"] not in kinds:
                continue
            if bytes(a & m for a, m in zip(idb, f["mask"])) == bytes(p & m for p, m in zip(f["pattern"], f["mask"])):
                return f
        return None

    def frame_to_cable(self, can_id, data):
        if self.channel is None or self.baud != self.bus_baud:
            return
        idb = struct.pack(">I", can_id)
        if self.channel == 5:
            if self.match(can_id, (FILTER_PASS,)):
                self.packet(0x00, idb + data)
            return
        # ISO15765: only ids named by a flow-control filter, reassembled
        f = self.match(can_id, (FILTER_FLOW,))
        if not f:
            return
        pci = data[0] >> 4
        if pci == 0:
            n = data[0] & 0x0F
            self.packet(0x00, idb + data[1:1 + n])
        elif pci == 1:
            total = ((data[0] & 0x0F) << 8) | data[1]
            self.iso_rx[can_id] = [total, bytearray(data[2:8])]
            self.packet(0x80, idb)
            fc = bytes([0x30, 0x00, 0x00])
            if f["txflags"] & TXFLAG_PAD:
                fc += b"\x00" * 5
            flow_id = struct.unpack(">I", f["flow"])[0]
            self.later(0.002, lambda: self.tester_frame(flow_id, fc))
        elif pci == 2 and can_id in self.iso_rx:
            total, acc = self.iso_rx[can_id]
            acc.extend(data[1:8])
            if len(acc) >= total:
                del self.iso_rx[can_id]
                self.packet(0x00, idb + bytes(acc[:total]))

    def background(self):
        if self.channel != 5 or self.sgw or not self.bus_ok():
            return
        now = time.time()
        if now < self.next_bg:
            return
        self.next_bg = now + 0.02
        n = int(now * 50)
        for can_id in (0x0F1, 0x121, 0x2E5, 0x3D9):
            self.frame_to_cable(can_id, struct.pack(">HHHH", n & 0xFFFF, can_id, 0, 0xAA55))
        if n % 5 == 0:
            self.frame_to_cable(0x4A3, b"\x01\x02\x03")
        self.frame_to_cable(0x3A0, bytes([0x10, 0x00, self.gear(), 0x00, 0xFF, 0x00, 0x00, 0x00]))

    # ----- cable commands -----
    def handle_line(self, line):
        cmd = line.strip()
        if not cmd:
            return
        self.log.append(("cmd", cmd))
        if cmd == "ati":
            self.text("ari main code version : 1.17.4877")
        elif cmd == "ata":
            self.text("aro")
        elif cmd == "atz":
            self.channel, self.filters = None, []
            self.text("aro")
        elif cmd.startswith("ato"):
            parts = cmd[4:].split()
            self.channel = int(cmd[3])
            self.flags, self.baud = int(parts[0]), int(parts[1])
            self.filters, self.iso_rx = [], {}
            if self.gear_t0 is None:
                self.gear_t0 = time.time()
            seq = parts[3] if len(parts) > 3 else ""
            self.text(("aro " + seq).strip())
        elif cmd.startswith("atc"):
            self.channel, self.filters = None, []
            self.text("aro")
        elif cmd.startswith("atr"):
            pin = int(cmd[3:].strip())
            volts = {8: 0, 12: 0, 16: 0 if self.no_power else 14225, 17: 5012}
            if pin in volts:
                self.text("arr %d %d" % (pin, volts[pin]))
        else:
            self.text("are 1")

    def handle_filter(self, header, payload):
        parts = header[4:].split()
        ftype, txflags, size = int(parts[0]), int(parts[1]), int(parts[2])
        f = {"type": ftype, "txflags": txflags, "mask": payload[:size], "pattern": payload[size:2 * size],
             "flow": payload[2 * size:3 * size]}
        self.log.append(("filter", f))
        if self.channel == 6 and ftype != FILTER_FLOW and not any(x["type"] == FILTER_FLOW for x in self.filters):
            self.text("are 23")     # ERR_NO_FLOW_CONTROL
            return
        self.filters.append(f)
        self.text("arf%d %d" % (self.channel or 0, len(self.filters)))

    def handle_transmit(self, header, payload):
        parts = header[4:].split()
        txflags = int(parts[1])
        seq = parts[3] if len(parts) > 3 else ""
        if not self.no_ack:
            self.text(("aro " + seq).strip())
        can_id = struct.unpack(">I", payload[:4])[0]
        data = payload[4:]
        if self.channel == 5:
            self.tester_frame(can_id, data)
        elif self.channel == 6:
            # J2534: an ISO15765 message needs a flow-control filter whose
            # flow-control id is the id being sent.
            ok = any(f["type"] == FILTER_FLOW and f["flow"] == payload[:4] for f in self.filters)
            if not ok and not (self.lenient or can_id == 0x7DF):
                return
            frame = bytes([len(data)]) + data
            if txflags & TXFLAG_PAD:
                frame += b"\x00" * (8 - len(frame))
            self.tester_frame(can_id, frame)
        if self.channel is not None:
            self.packet(0x10, payload[:4])

    def pump(self):
        while True:
            nl = self.buf.find(b"\n")
            if nl < 0:
                return
            line = self.buf[:nl + 1]
            head = line.decode("latin1").strip()
            if head.startswith("atf") or head.startswith("att"):
                parts = head[4:].split()
                if head.startswith("atf"):
                    need = int(parts[2]) * (3 if int(parts[0]) == FILTER_FLOW else 2)
                else:
                    need = int(parts[0])
                if len(self.buf) < nl + 1 + need:
                    return
                payload = self.buf[nl + 1:nl + 1 + need]
                self.buf = self.buf[nl + 1 + need:]
                if head.startswith("atf"):
                    self.handle_filter(head, payload)
                else:
                    self.handle_transmit(head, payload)
            else:
                self.buf = self.buf[nl + 1:]
                self.handle_line(head)

    def run(self):
        while True:
            r, _, _ = select.select([self.master], [], [], 0.005)
            if r:
                try:
                    data = os.read(self.master, 4096)
                except OSError:
                    data = b""
                if data:
                    self.buf += data
                    self.pump()
            now = time.time()
            due = [t for t in self.timers if t[0] <= now]
            self.timers = [t for t in self.timers if t[0] > now]
            for _, fn in due:
                fn()
            self.background()


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(2)
    Sim().run()
