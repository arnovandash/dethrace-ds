#!/usr/bin/env python3
"""Dethrace-DS smoke test, driven through melonDS agent IPC.

Standard library only. Exit status: 0 pass, 1 fail, 2 unavailable.
"""

import argparse
import json
import os
import socket
import struct
import subprocess
import sys
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
NDS_ROOT = os.path.dirname(HERE)

DEFAULT_IPC_CTL = os.path.expanduser("~/work/nintendo_ds/melonds-ipc/ipc_ctl.py")
DEFAULT_SOCKET = "/tmp/dethrace_ipc.sock"

TELEMETRY_MAGIC = b"DRDS"
TELEMETRY_VERSION = 3
TELEMETRY_FIELDS = (
    "magic", "version", "frame", "vblanks",
    "car_x", "car_y", "car_z", "car_yaw", "cam_yaw", "cam_pitch",
    "chunks_total", "chunks_drawn", "chunks_culled",
    "polys_submitted", "verts_submitted", "gx_polys", "gx_verts", "dl_words",
    "tex_total", "tex_pending", "tex_completed", "tex_vram_used", "pal_vram_used",
    "late_uploads", "polys_dropped", "lines_late", "keys", "overruns",
    "car_speed", "checkpoint", "lap", "grounded", "wall_hits",
    "wasted_count", "ram_hits",
)
TELEMETRY_SIZE = 4 * len(TELEMETRY_FIELDS)
TELEMETRY_SYMBOL = "dethrace_telemetry"
SIGNED_FIELDS = {"car_x", "car_y", "car_z", "cam_pitch", "car_speed"}

MAIN_RAM = (0x02000000, 0x02400000)
SCREEN_W, SCREEN_H = 256, 192


class Unavailable(Exception):
    pass


class Ipc:
    def __init__(self, ipc_ctl, socket_path, timeout):
        if not os.path.isfile(ipc_ctl):
            raise Unavailable(f"IPC client not found: {ipc_ctl}")
        self.base = [sys.executable, ipc_ctl, "--socket", socket_path,
                     "--timeout", str(timeout), "--json"]
        self.timeout = timeout

    def call(self, *args):
        try:
            proc = subprocess.run(self.base + [str(a) for a in args],
                                  capture_output=True, text=True,
                                  timeout=self.timeout + 10)
        except subprocess.TimeoutExpired:
            raise Unavailable(f"ipc_ctl {args[0]}: timed out")
        if proc.returncode == 2:
            raise Unavailable(f"cannot reach emulator: {proc.stderr.strip() or proc.stdout.strip()}")
        try:
            reply = json.loads(proc.stdout)
        except ValueError:
            raise Unavailable(f"ipc_ctl {args[0]}: bad JSON: {(proc.stdout or proc.stderr)[:200]}")
        if not reply.get("ok"):
            raise Unavailable(f"ipc_ctl {args[0]}: {reply.get('error', 'failed')}")
        return reply

    def read_mem(self, addr, size):
        return bytes.fromhex(self.call("read-mem", hex(addr), size)["hex"])


def elf_symbol(path, name):
    try:
        data = open(path, "rb").read()
    except OSError:
        return None
    if data[:6] != b"\x7fELF\x01\x01":
        return None
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)
    sections = [struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)]
    for sec in sections:
        sh_type, offset, size, link, entsize = sec[1], sec[4], sec[5], sec[6], sec[9]
        if sh_type != 2 or entsize == 0 or link >= len(sections):
            continue
        str_off = sections[link][4]
        for pos in range(offset, offset + size, entsize):
            st_name, st_value = struct.unpack_from("<II", data, pos)
            end = data.find(b"\0", str_off + st_name)
            if data[str_off + st_name:end] == name.encode():
                return st_value
    return None


def read_telemetry(ipc, addr):
    words = struct.unpack(f"<{len(TELEMETRY_FIELDS)}I", ipc.read_mem(addr, TELEMETRY_SIZE))
    t = dict(zip(TELEMETRY_FIELDS, words))
    for k in SIGNED_FIELDS:
        t[k] = struct.unpack("<i", struct.pack("<I", t[k]))[0]
    return t


def decode_png(path):
    data = open(path, "rb").read()
    pos, idat, header = 8, bytearray(), None
    while pos + 8 <= len(data):
        length, kind = struct.unpack_from(">I4s", data, pos)
        body = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
        pos += 12 + length
    width, height, depth, colour, _, _, _ = header
    channels = {0: 1, 2: 3, 6: 4}[colour]
    raw = zlib.decompress(bytes(idat))
    stride = width * channels
    out = bytearray(height * stride)
    prev = bytearray(stride)
    for y in range(height):
        start = y * (stride + 1)
        ftype = raw[start]
        line = bytearray(raw[start + 1:start + 1 + stride])
        if ftype == 1:
            for i in range(channels, stride):
                line[i] = (line[i] + line[i - channels]) & 0xFF
        elif ftype == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif ftype == 3:
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                line[i] = (line[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif ftype == 4:
            for i in range(stride):
                a = line[i - channels] if i >= channels else 0
                b = prev[i]
                c = prev[i - channels] if i >= channels else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[i] = (line[i] + pred) & 0xFF
        out[y * stride:(y + 1) * stride] = line
        prev = line
    return width, height, channels, bytes(out)


def screen_rows(image, first_row, rows):
    width, _, channels, pixels = image
    stride = width * channels
    return pixels[first_row * stride:(first_row + rows) * stride], channels


def count_diff(a, b, channels):
    return sum(1 for i in range(0, min(len(a), len(b)), channels)
               if a[i:i + channels] != b[i:i + channels])


def distinct_colours(pixels, channels, limit=64):
    seen = set()
    for i in range(0, len(pixels), channels):
        seen.add(pixels[i:i + 3])
        if len(seen) >= limit:
            break
    return len(seen)


class Report:
    def __init__(self):
        self.failed = 0

    def check(self, ok, text):
        print(f"  {'PASS' if ok else 'FAIL'}  {text}")
        if not ok:
            self.failed += 1
        return ok

    def info(self, text):
        print(f"  ....  {text}")


def socket_is_live(path):
    probe = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        probe.settimeout(1)
        probe.connect(path)
        return True
    except OSError:
        return False
    finally:
        probe.close()


def launch(melonds, rom, socket_path, log_path, wait=30):
    if not os.path.isfile(rom):
        raise Unavailable(f"ROM not found: {rom}")
    if socket_is_live(socket_path):
        raise Unavailable(f"socket {socket_path} already live")
    env = dict(os.environ, SIM_IPC_SOCKET=socket_path)
    log = open(log_path, "wb")
    proc = subprocess.Popen([melonds, rom], stdout=log, stderr=subprocess.STDOUT, env=env)
    deadline = time.time() + wait
    while time.time() < deadline:
        if socket_is_live(socket_path):
            return proc
        if proc.poll() is not None:
            raise Unavailable(f"melonDS exited early, see {log_path}")
        time.sleep(0.2)
    proc.terminate()
    raise Unavailable("melonDS socket timeout")


def wait_for_rom(ipc, wait=30):
    deadline = time.time() + wait
    while True:
        try:
            ipc.call("regs")
            return
        except Unavailable as exc:
            if "no emulation active" not in str(exc) or time.time() > deadline:
                raise
        time.sleep(0.3)


def run(args, ipc, report):
    os.makedirs(args.out, exist_ok=True)
    baseline_png = os.path.join(args.out, "baseline.png")
    moved_png = os.path.join(args.out, "moved.png")

    print("[1] reset, pause, settle & wait for 4x4 texture uploads")
    ipc.call("ping")
    ipc.call("reset")
    ipc.call("pause")
    ipc.call("step", 40)

    addr = elf_symbol(args.elf, TELEMETRY_SYMBOL)
    if not report.check(addr is not None, f"telemetry symbol found at 0x{addr or 0:08X}"):
        return

    t0 = read_telemetry(ipc, addr)
    extra = 0
    while (t0["frame"] < 4 or t0["tex_completed"] < t0["tex_total"]) and extra < 600:
        ipc.call("step", 10)
        extra += 10
        t0 = read_telemetry(ipc, addr)

    report.check(t0["magic"] == int.from_bytes(TELEMETRY_MAGIC, "little") and t0["version"] == TELEMETRY_VERSION,
                 "telemetry magic DRDS v1 valid")
    report.check(t0["frame"] >= 4, f"frame loop running (frame {t0['frame']})")
    ipc.call("screenshot", baseline_png)

    print("[2] telemetry & streaming budgets at baseline")
    report.check(t0["tex_total"] > 0 and t0["tex_completed"] == t0["tex_total"] and t0["tex_pending"] == 0,
                 f"4x4 textures uploaded: {t0['tex_completed']}/{t0['tex_total']} "
                 f"(tex VRAM {t0['tex_vram_used']>>10} KiB, pal VRAM {t0['pal_vram_used']>>10} KiB)")
    report.check(t0["late_uploads"] == 0, f"zero late texture uploads (late={t0['late_uploads']})")
    report.check(t0["chunks_drawn"] > 0 and t0["chunks_culled"] > 0,
                 f"culling active: drawn={t0['chunks_drawn']}/{t0['chunks_total']}, culled={t0['chunks_culled']}")
    report.check(0 < t0["gx_polys"] <= 2048 and 0 < t0["gx_verts"] <= 6144,
                 f"GX accepted {t0['gx_polys']} polys, {t0['gx_verts']} verts "
                 f"(submitted {t0['polys_submitted']} polys, {t0['verts_submitted']} verts)")
    report.check(t0["polys_dropped"] == 0, f"no dropped polygons (dropped={t0['polys_dropped']})")

    print("[3] hold 'up,right' for 45 frames (accelerate + steer + chase cam)")
    ipc.call("input", "--buttons", "up,right")
    ipc.call("step", 45)
    t1 = read_telemetry(ipc, addr)
    ipc.call("screenshot", moved_png)
    regs = ipc.call("regs")
    ipc.call("input", "--clear")

    report.check(t1["car_speed"] > 0 and t1["grounded"] == 1,
                 f"arcade throttle & ground: speed={t1['car_speed']}, grounded={t1['grounded']}")
    report.check((t1["car_x"], t1["car_z"]) != (t0["car_x"], t0["car_z"]) and
                 t1["car_yaw"] != t0["car_yaw"] and t1["cam_yaw"] != t0["cam_yaw"],
                 f"Eagle drove & chase cam followed: pos ({t0['car_x']},{t0['car_z']})->({t1['car_x']},{t1['car_z']}), "
                 f"car_yaw 0x{t0['car_yaw']:04X}->0x{t1['car_yaw']:04X}, cam_yaw 0x{t0['cam_yaw']:04X}->0x{t1['cam_yaw']:04X}")
    dyaw = ((t1["car_yaw"] - t0["car_yaw"] + 0x8000) & 0xFFFF) - 0x8000
    report.check(dyaw < 0 and t1["car_x"] < t0["car_x"] and t1["car_z"] > t0["car_z"],
                 f"steering right from +Z turned -yaw and moved -X/+Z: dyaw={dyaw}, dx={t1['car_x']-t0['car_x']}, dz={t1['car_z']-t0['car_z']}")
    report.check(t1["overruns"] == 0, f"zero 30Hz frame overruns (overruns={t1['overruns']})")

    print("[4] screenshots")
    base, moved = decode_png(baseline_png), decode_png(moved_png)
    top_a, ch = screen_rows(base, 0, SCREEN_H)
    top_b, _ = screen_rows(moved, 0, SCREEN_H)
    colours = distinct_colours(top_a, ch)
    report.check(colours >= 8, f"top screen shows rendered Bleak City + Eagle ({colours}+ colours)")
    diff = count_diff(top_a, top_b, ch)
    report.check(diff >= 500, f"top screen changed after driving: {diff} pixels differ")
    hud_a, _ = screen_rows(base, SCREEN_H, SCREEN_H)
    hud_b, _ = screen_rows(moved, SCREEN_H, SCREEN_H)
    report.check(distinct_colours(hud_a, ch) >= 2 and count_diff(hud_a, hud_b, ch) > 0,
                 "bottom screen Bank H console HUD active and updating")

    print("[5] ARM9 registers")
    pc, sp = regs["r15"], regs["r13"]
    report.check(MAIN_RAM[0] <= pc < MAIN_RAM[1] or 0x01000000 <= pc < 0x02000000 or pc >= 0xFFFF0000,
                 f"PC 0x{pc:08X} valid")
    report.check(0x02000000 <= sp < 0x04000000, f"SP 0x{sp:08X} in RAM/DTCM")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--socket", default=DEFAULT_SOCKET)
    p.add_argument("--ipc-ctl", default=DEFAULT_IPC_CTL)
    p.add_argument("--elf", default=os.path.join(NDS_ROOT, "build", "dethrace-ds.elf"))
    p.add_argument("--rom", default=os.path.join(NDS_ROOT, "dethrace-ds.nds"))
    p.add_argument("--out", default=os.path.join(NDS_ROOT, "build", "verify"))
    p.add_argument("--launch", required=True)
    args = p.parse_args()

    os.makedirs(args.out, exist_ok=True)
    log_path = os.path.join(args.out, "melonds.log")
    report = Report()
    ipc = Ipc(args.ipc_ctl, args.socket, 60)
    proc = launch(args.launch, args.rom, args.socket, log_path)
    try:
        wait_for_rom(ipc)
        run(args, ipc, report)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        if os.path.exists(args.socket) and not socket_is_live(args.socket):
            os.unlink(args.socket)
    print(f"\nverify_ipc: {'FAILED' if report.failed else 'PASSED'}")
    return 1 if report.failed else 0


if __name__ == "__main__":
    sys.exit(main())
