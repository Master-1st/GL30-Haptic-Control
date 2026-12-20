"""Read an R11_CALIBRATE mailbox via a local OpenOCD Tcl server.

Default mode is read-only. The explicit motion flag never programs flash,
halts a CPU, restarts a target or connects to a network host.
"""
import argparse
import math
from pathlib import Path
import re
import socket
import struct
import time

ROOT = Path(__file__).resolve().parents[1]
MAP = ROOT / "cubemx/GL30_AMOLED_V7/MDK-ARM/R11_CALIBRATE/R11_CALIBRATE.map"
HEADER = ROOT / "config/commissioned.local.h"
MAGIC = 0x474C3131
START = 0x414C4947
UID_ADDR = 0x1FFF7590


def locate(path):
    data = path.read_text(encoding="ascii", errors="replace")
    matches = re.findall(r"^\s*g_gl30_align_box\s+(0x[\da-fA-F]+)\s+Data\s+48\b", data, re.M)
    if len(matches) != 1:
        raise ValueError("Use the map generated with the installed R11_CALIBRATE image.")
    addr = int(matches[0], 16)
    if addr % 4 or not 0x20000000 <= addr <= 0x2001FFD0:
        raise ValueError("Invalid SRAM mailbox address.")
    return addr


class Link:
    def __init__(self, conn):
        self.conn = conn

    def rpc(self, command):
        self.conn.sendall(command.encode("ascii") + b"\x1a")
        reply = bytearray()
        while not reply.endswith(b"\x1a"):
            part = self.conn.recv(512)
            if not part or len(reply) + len(part) > 1024:
                raise RuntimeError("OpenOCD transport error.")
            reply.extend(part)
        return reply[:-1].decode("ascii").strip()

    def read(self, addr, count):
        values = self.rpc(f"read_memory 0x{addr:08x} 32 {count}").split()
        if len(values) != count:
            raise RuntimeError("OpenOCD did not return the requested words.")
        words = tuple(int(v, 0) for v in values)
        if not all(0 <= x <= 0xFFFFFFFF for x in words):
            raise ValueError("Read outside uint32.")
        return words

    def write(self, addr, value):
        reply = self.rpc(f"write_memory 0x{addr:08x} 32 {{0x{value:08x}}}")
        if reply:
            raise RuntimeError(f"OpenOCD write failed: {reply}")


def snapshot(link, address, uid):
    words = link.read(address, 12)
    if words[0] != MAGIC or words[6:9] != uid or uid in ((0,)*3, (0xFFFFFFFF,)*3):
        raise RuntimeError("Wrong firmware, map or device identity.")
    return words


def calibration(words):
    zero, sign = struct.unpack("<ff", struct.pack("<II", *words[9:11]))
    if words[4] != 2 or words[5] or words[11] != 1 or sign not in (-1.0, 1.0) or \
            not math.isfinite(zero) or abs(zero) > 3.141593:
        raise RuntimeError("No valid result with the bridge confirmed off.")
    return ("/* Local result for this MCU and unchanged phase wiring. */\n" +
            "".join(f"#define GL30_UNIT_UID{i} 0x{x:08x}u\n" for i, x in enumerate(words[6:9])) +
            f"#define GL30_ELECTRICAL_ZERO_RAD ({zero:.9e}f)\n"
            f"#define GL30_PHASE_DIRECTION ({sign:.1f}f)\n")


def run(link, address, move, output):
    uid = link.read(UID_ADDR, 3)
    box = snapshot(link, address, uid)
    print(f"ready={box[3]} stage={box[4]} faults=0x{box[5]:x} bridge_off={box[11]}")
    if not move:
        return
    if output.exists():
        raise FileExistsError("Archive the previous commissioned.local.h before recalibrating.")
    if box[1:6] != (0, 0, 1, 0, 0) or box[11] != 1:
        raise RuntimeError("Idle, stationary, ready and bridge off are required.")
    deadline = time.monotonic() + 8
    seen_running = False
    try:
        link.write(address + 8, 1)
        link.write(address + 4, START)
        token = 1
        while time.monotonic() < deadline:
            time.sleep(0.03)
            box = snapshot(link, address, uid)
            if time.monotonic() >= deadline:
                raise RuntimeError("Sweep timeout.")
            if box[2] != token or box[5] or box[4] not in (1, 2):
                raise RuntimeError(f"Session lost or rejected: stage={box[4]} fault=0x{box[5]:x}")
            if box[4] == 2:
                if not seen_running:
                    raise RuntimeError("No observed live sweep.")
                # Obtain a second stable result after the foreground has
                # published both the measured angle and the physical OFF pins.
                time.sleep(0.03)
                final = snapshot(link, address, uid)
                if time.monotonic() >= deadline:
                    raise RuntimeError("Sweep timeout.")
                if final != box:
                    raise RuntimeError("Inconsistent result. Inspect the target.")
                result = calibration(final)
                break
            seen_running = True
            token += 1
            link.write(address + 8, token)
        else:
            raise RuntimeError("Sweep timeout.")
    finally:
        # A broken connection also stops the 150 ms firmware heartbeat.
        link.write(address + 8, 0)
    with output.open("x", encoding="ascii", newline="\n") as f:
        f.write(result)
    print("Bridge off. Rebuild R11_PRODUCT for this board only.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--map", type=Path, default=MAP)
    p.add_argument("--move-unloaded-motor", action="store_true",
                   help="Request one six-second low-voltage sweep. Secure the unloaded motor first.")
    args = p.parse_args()
    addr = locate(args.map)
    with socket.create_connection(("127.0.0.1", 6666), timeout=0.30) as conn:
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        run(Link(conn), addr, args.move_unloaded_motor, HEADER)


if __name__ == "__main__":
    try:
        main()
    except (KeyboardInterrupt, OSError, RuntimeError, ValueError) as exc:
        raise SystemExit(f"Stopped without a new calibration. {exc}") from exc
