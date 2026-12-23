#!/usr/bin/env python3
"""AmpCat CLI — Command-line & scripting interface for AmpCat USB-C Power Monitor.

Zero external pip dependencies (uses system libusb-1.0 directly).
Shares the exact same WebUSB Vendor-Specific Bulk protocol as the Chrome WebUI.

Examples:
  python3 firmware/tools/ampcat.py info [--json]
  python3 firmware/tools/ampcat.py power 5.0|3.7|3.3|off [--auto 0|1]
  python3 firmware/tools/ampcat.py reboot-dut [off_ms]
  python3 firmware/tools/ampcat.py ocp 500 [--delay 2]  |  ocp off
  python3 firmware/tools/ampcat.py mux usb|hiz|uart [--baud 115200]
  python3 firmware/tools/ampcat.py range auto|ua|ma|a
  python3 firmware/tools/ampcat.py measure [--seconds 2] [--rate 1k|10k] [--json]
  python3 firmware/tools/ampcat.py record 5 -o capture.csv [--rate 10k]
  python3 firmware/tools/ampcat.py blackbox [-o bb.csv] [--json]
  python3 firmware/tools/ampcat.py cal zero | cal reset
  python3 firmware/tools/ampcat.py led <brightness 0..100>
  python3 firmware/tools/ampcat.py flash firmware/app/build/ampcat_firmware.bin
"""

import argparse
import csv
import ctypes
import ctypes.util
import json
import struct
import subprocess
import sys
import time
from pathlib import Path

VID = 0x4348
PID = 0x55E0
EP_CTRL_OUT = 0x01
EP_CTRL_IN = 0x81
EP_STREAM_IN = 0x82
IFACE = 0

CTRL_REQ_M0 = 0xAA
CTRL_REQ_M1 = 0x55
CTRL_RSP_M0 = 0xAA
CTRL_RSP_M1 = 0x56

CMD_GET_INFO = 0x01
CMD_GET_BLACKBOX = 0x02
CMD_SET_STREAM = 0x03
CMD_CALIBRATE_ZERO = 0x04
CMD_CALIBRATE_GAIN = 0x05
CMD_SET_LED = 0x06
CMD_CLEAR_BLACKBOX = 0x07
CMD_SET_VOUT_MODE = 0x08
CMD_PULSE_COLD_REBOOT = 0x09
CMD_SET_OCP_CONFIG = 0x0A
CMD_SET_DATA_MUX = 0x0B
CMD_UART_TX_DATA = 0x0C
CMD_SET_RANGE_MODE = 0x0D
CMD_RESET_CAL = 0x0E
CMD_GET_ADC_BLOCK = 0x0F
CMD_ENTER_BOOTLOADER = 0xF0

PKT_MAGIC_STREAM = 0xAC01
PKT_MAGIC_EVENT = 0xAC04

STATUS_NAMES = {
    0: "OK",
    1: "ERR_BAD_CMD",
    2: "ERR_PARAM",
    3: "ERR_DISCHARGE_TIMEOUT",
    4: "ERR_FAULT_LOCKED",
    5: "ERR_FLASH",
}
VOUT_NAMES = {0: "OFF (0V)", 1: "3.3V LDO", 2: "3.7V LiPo", 3: "5.0V USB"}
VOUT_MAP = {"off": 0, "0": 0, "3.3": 1, "3v3": 1, "3.7": 2, "3v7": 2, "5": 3, "5.0": 3, "5v": 3}
RANGE_NAMES = {0: "uA (100R)", 1: "mA (1R)", 2: "A (20mR)", 0xFF: "AUTO"}
RANGE_MAP = {"auto": 0xFF, "ua": 0, "ma": 1, "a": 2}
MUX_NAMES = {0: "Hi-Z", 1: "USB 2.0 HS", 2: "UART4"}
MUX_MAP = {"hiz": 0, "off": 0, "usb": 1, "uart": 2}
ATTACH_NAMES = {0: "OPEN", 1: "USB-C", 2: "CAT-TAIL", 3: "FAULT"}
STREAM_NAMES = {0: "OFF", 1: "1 kSPS", 2: "10 kSPS"}


def decode_bb_current_ua(enc: int) -> float:
    scale = (enc >> 14) & 0x03
    val = enc & 0x3FFF
    if scale == 0:
        return val * 0.1
    if scale == 1:
        return val * 10.0
    return val * 1000.0


def fmt_current_ua(ua: float) -> str:
    a = abs(ua)
    if a < 1000.0:
        return f"{ua:.1f} uA"
    if a < 1_000_000.0:
        return f"{ua / 1000.0:.3f} mA"
    return f"{ua / 1_000_000.0:.4f} A"


class AmpCatUSB:
    def __init__(self):
        lib_name = ctypes.util.find_library("usb-1.0") or "libusb-1.0.so.0"
        self.lib = ctypes.CDLL(lib_name)

        self.lib.libusb_init.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
        self.lib.libusb_init.restype = ctypes.c_int
        self.lib.libusb_exit.argtypes = [ctypes.c_void_p]
        self.lib.libusb_exit.restype = None
        self.lib.libusb_open_device_with_vid_pid.argtypes = [
            ctypes.c_void_p, ctypes.c_uint16, ctypes.c_uint16
        ]
        self.lib.libusb_open_device_with_vid_pid.restype = ctypes.c_void_p
        self.lib.libusb_close.argtypes = [ctypes.c_void_p]
        self.lib.libusb_close.restype = None
        self.lib.libusb_claim_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.lib.libusb_claim_interface.restype = ctypes.c_int
        self.lib.libusb_release_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.lib.libusb_release_interface.restype = ctypes.c_int
        self.lib.libusb_set_auto_detach_kernel_driver.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.lib.libusb_set_auto_detach_kernel_driver.restype = ctypes.c_int
        self.lib.libusb_bulk_transfer.argtypes = [
            ctypes.c_void_p, ctypes.c_ubyte, ctypes.POINTER(ctypes.c_ubyte),
            ctypes.c_int, ctypes.POINTER(ctypes.c_int), ctypes.c_uint
        ]
        self.lib.libusb_bulk_transfer.restype = ctypes.c_int
        self.lib.libusb_error_name.argtypes = [ctypes.c_int]
        self.lib.libusb_error_name.restype = ctypes.c_char_p

        self.ctx = ctypes.c_void_p()
        self.handle = None
        self.seq = 0
        rc = self.lib.libusb_init(ctypes.byref(self.ctx))
        if rc != 0:
            raise RuntimeError(f"libusb_init failed: {self._err(rc)}")

    def _err(self, rc: int) -> str:
        name = self.lib.libusb_error_name(rc)
        return f"{rc} ({name.decode() if name else '?'})"

    def open(self, wait: bool = False, timeout_s: float = 10.0) -> bool:
        deadline = time.monotonic() + timeout_s
        while True:
            h = self.lib.libusb_open_device_with_vid_pid(self.ctx, VID, PID)
            if h:
                self.handle = h
                self.lib.libusb_set_auto_detach_kernel_driver(self.handle, 1)
                rc = self.lib.libusb_claim_interface(self.handle, IFACE)
                if rc == 0:
                    return True
                self.lib.libusb_close(self.handle)
                self.handle = None
            if not wait or time.monotonic() >= deadline:
                return False
            time.sleep(0.05)

    def close(self):
        if self.handle:
            self.lib.libusb_release_interface(self.handle, IFACE)
            self.lib.libusb_close(self.handle)
            self.handle = None
        if self.ctx:
            self.lib.libusb_exit(self.ctx)
            self.ctx = None

    def cmd(self, cid: int, payload: bytes = b"", timeout_ms: int = 3000) -> bytes:
        self.seq = (self.seq + 1) & 0xFF
        req = bytes([CTRL_REQ_M0, CTRL_REQ_M1, cid, self.seq]) + payload
        out_buf = (ctypes.c_ubyte * len(req)).from_buffer_copy(req)
        xfer = ctypes.c_int(0)
        rc = self.lib.libusb_bulk_transfer(
            self.handle, EP_CTRL_OUT, out_buf, len(req), ctypes.byref(xfer), timeout_ms
        )
        if rc != 0 or xfer.value != len(req):
            raise RuntimeError(f"Control OUT failed: {self._err(rc)}")

        in_buf = (ctypes.c_ubyte * 512)()
        rc = self.lib.libusb_bulk_transfer(
            self.handle, EP_CTRL_IN, in_buf, 512, ctypes.byref(xfer), timeout_ms
        )
        if rc != 0:
            raise RuntimeError(f"Control IN failed: {self._err(rc)}")
        rsp = bytes(in_buf[: xfer.value])
        if len(rsp) < 5 or rsp[0] != CTRL_RSP_M0 or rsp[1] != CTRL_RSP_M1:
            raise RuntimeError(f"Bad response header: {rsp.hex()}")
        if rsp[4] != 0:
            raise RuntimeError(f"Device error {rsp[4]} ({STATUS_NAMES.get(rsp[4], '?')})")
        return rsp[5:]

    def read_stream_pkt(self, timeout_ms: int = 1000) -> bytes:
        in_buf = (ctypes.c_ubyte * 512)()
        xfer = ctypes.c_int(0)
        rc = self.lib.libusb_bulk_transfer(
            self.handle, EP_STREAM_IN, in_buf, 512, ctypes.byref(xfer), timeout_ms
        )
        if rc == -7:  # LIBUSB_ERROR_TIMEOUT
            return b""
        if rc != 0:
            raise RuntimeError(f"Stream IN failed: {self._err(rc)}")
        return bytes(in_buf[: xfer.value])


def get_info(dev: AmpCatUSB) -> dict:
    p = dev.cmd(CMD_GET_INFO)
    (
        fw_ver, hw_ver, chip_id, uid0, uid1, uid2,
        vdda_mv, vbus_mv, i_100na,
        vout, auto_pol, rng, rng_lock, mux, attach,
        ocp_en, ocp_trip, ocp_ma, ocp_delay_ms,
        stream, led_br, uart_baud, cal_ok, usb_hs, bb_cnt, uptime_ms
    ) = struct.unpack("<HHIIIIHHiBBBBBBBBHHBBIBBHI", p[:54])
    i_ua = i_100na * 0.1
    v_v = vbus_mv / 1000.0
    return {
        "fw_version": f"{fw_ver >> 8}.{fw_ver & 0xFF:02d}",
        "hw_version": f"{hw_ver >> 8}.{hw_ver & 0xFF:02d}",
        "chip_id": f"0x{chip_id:08X}",
        "uid": f"{uid2:08X}-{uid1:08X}-{uid0:08X}",
        "usb_speed": "480 Mbps (High-Speed)" if usb_hs else "12 Mbps (Full-Speed)",
        "vdda_v": round(vdda_mv / 1000.0, 4),
        "vbus_v": round(v_v, 3),
        "current_ua": round(i_ua, 1),
        "power_mw": round(v_v * i_ua / 1000.0, 3),
        "vout_mode": VOUT_NAMES.get(vout, str(vout)),
        "auto_policy": bool(auto_pol),
        "range_active": RANGE_NAMES.get(rng, str(rng)),
        "range_lock": RANGE_NAMES.get(rng_lock, str(rng_lock)),
        "mux_mode": MUX_NAMES.get(mux, str(mux)),
        "attach_state": ATTACH_NAMES.get(attach, str(attach)),
        "ocp_enabled": bool(ocp_en),
        "ocp_tripped": bool(ocp_trip),
        "ocp_limit_ma": ocp_ma,
        "ocp_delay_ms": ocp_delay_ms,
        "stream_mode": STREAM_NAMES.get(stream, str(stream)),
        "led_brightness_pct": led_br,
        "uart_baud": uart_baud,
        "cal_saved": bool(cal_ok),
        "blackbox_seconds": bb_cnt,
        "uptime_ms": uptime_ms,
    }


def get_adc_block(dev: AmpCatUSB) -> dict:
    """Read one 1 ms block on firmware 1.02+ over high-speed USB."""
    payload = dev.cmd(CMD_GET_ADC_BLOCK)
    header = struct.Struct("<IBBBBffff")
    if len(payload) != header.size + 10 * 6 * 2:
        raise ValueError("Unexpected ADC block size")
    ts_ms, channels, frames, rng, blank, bias, scale, zero, gain = header.unpack_from(payload)
    if (channels, frames) != (6, 10) or rng > 2 or blank > frames:
        raise ValueError("Invalid ADC block header")
    return {
        "ts_ms": ts_ms, "range": rng, "blank": blank, "bias_code": bias,
        "mv_per_code": scale, "zero_mid_mv": zero, "gain_mid": gain,
        "frames": list(struct.iter_unpack("<6H", payload[header.size:])),
    }


def parse_stream_pkt(pkt: bytes):
    if len(pkt) < 16:
        return None
    magic, seq, ts_ms, rate, vbus_mv, vdda_mv, flags, count = struct.unpack("<HHIHHHBB", pkt[:16])
    if magic != PKT_MAGIC_STREAM:
        return None
    range_len = (count + 3) // 4
    if not 1 <= count <= 100 or rate not in (1000, 10000) or len(pkt) < 16 + count * 4 + range_len:
        return None
    samples = struct.unpack(f"<{count}i", pkt[16 : 16 + count * 4])
    rng_bytes = pkt[16 + count * 4 :]
    quality = rng_bytes[range_len:]
    if quality and len(quality) < (count + 7) // 8:
        return None
    settling = [(quality[i // 8] >> (i % 8)) & 1 for i in range(count)] if quality else None
    ranges = []
    for idx in range(count):
        b = rng_bytes[idx >> 2]
        ranges.append((b >> ((idx & 3) * 2)) & 0x03)
    return {
        "seq": seq,
        "ts_ms": ts_ms,
        "rate": rate,
        "vbus_v": vbus_mv / 1000.0,
        "vdda_v": vdda_mv / 1000.0,
        "flags": flags,
        "samples_ua": [s * 0.1 for s in samples],
        "ranges": ranges,
        "settling": settling,
    }


def collect_stream(dev: AmpCatUSB, seconds: float, rate_mode: int, csv_path: Path | None = None):
    dev.cmd(CMD_SET_STREAM, bytes([rate_mode]))
    all_ua = []
    all_v = []
    dropped = 0
    last_seq = None
    writer = None
    f_out = None
    if csv_path:
        f_out = csv_path.open("w", newline="")
        writer = csv.writer(f_out)
        writer.writerow(["time_s", "current_uA", "voltage_V", "power_mW", "range"])

    t0 = time.monotonic()
    sample_idx = 0
    try:
        while (time.monotonic() - t0) < seconds:
            pkt = dev.read_stream_pkt(timeout_ms=500)
            if not pkt:
                continue
            parsed = parse_stream_pkt(pkt)
            if not parsed:
                continue
            if last_seq is not None:
                diff = (parsed["seq"] - last_seq) & 0xFFFF
                if diff > 1:
                    dropped += diff - 1
            last_seq = parsed["seq"]

            dt = 1.0 / parsed["rate"]
            v = parsed["vbus_v"]
            for u, r in zip(parsed["samples_ua"], parsed["ranges"]):
                all_ua.append(u)
                all_v.append(v)
                if writer:
                    writer.writerow([f"{sample_idx * dt:.6f}", f"{u:.1f}", f"{v:.3f}", f"{v * u / 1000.0:.4f}", r])
                sample_idx += 1
    finally:
        try:
            dev.cmd(CMD_SET_STREAM, bytes([0]))
        except Exception:
            pass
        if f_out:
            f_out.close()

    if not all_ua:
        raise RuntimeError("No stream samples received")

    avg_ua = sum(all_ua) / len(all_ua)
    min_ua = min(all_ua)
    max_ua = max(all_ua)
    avg_v = sum(all_v) / len(all_v)
    dur_s = len(all_ua) / (10000.0 if rate_mode == 2 else 1000.0)
    mah = (avg_ua / 1000.0) * (dur_s / 3600.0)
    mwh = (avg_v * avg_ua / 1000.0) * (dur_s / 3600.0)
    return {
        "samples": len(all_ua),
        "duration_s": round(dur_s, 3),
        "rate_hz": 10000 if rate_mode == 2 else 1000,
        "dropped_packets": dropped,
        "voltage_v": round(avg_v, 3),
        "avg_ua": round(avg_ua, 1),
        "min_ua": round(min_ua, 1),
        "max_ua": round(max_ua, 1),
        "avg_power_mw": round(avg_v * avg_ua / 1000.0, 3),
        "charge_mah": round(mah, 6),
        "energy_mwh": round(mwh, 6),
    }


def fetch_blackbox(dev: AmpCatUSB) -> list[dict]:
    entries = []
    idx = 0
    while True:
        p = dev.cmd(CMD_GET_BLACKBOX, struct.pack("<HH", idx, 60))
        total, cnt = struct.unpack("<HH", p[:4])
        for i in range(cnt):
            mn, av, mx, vmv = struct.unpack("<HHHH", p[4 + i * 8 : 4 + (i + 1) * 8])
            entries.append({
                "sec_ago": total - (idx + i) - 1,
                "min_ua": round(decode_bb_current_ua(mn), 1),
                "avg_ua": round(decode_bb_current_ua(av), 1),
                "max_ua": round(decode_bb_current_ua(mx), 1),
                "vbus_v": round(vmv / 1000.0, 3),
            })
        idx += cnt
        if cnt == 0 or idx >= total:
            break
    return entries


def main():
    p = argparse.ArgumentParser(description="AmpCat USB-C Power Monitor CLI")
    sub = p.add_subparsers(dest="cmd", required=True)

    p_info = sub.add_parser("info", help="Show device telemetry and status")
    p_info.add_argument("--json", action="store_true")

    p_pwr = sub.add_parser("power", help="Set power rail: off | 3.3 | 3.7 | 5.0")
    p_pwr.add_argument("mode", choices=sorted(VOUT_MAP.keys()))
    p_pwr.add_argument("--auto", type=int, choices=[0, 1], default=None, help="Auto-5V on USB-C attach")

    p_reb = sub.add_parser("reboot-dut", help="Hard cold reboot (QOD + Hi-Z)")
    p_reb.add_argument("off_ms", nargs="?", type=int, default=200)
    p_reb.add_argument("--no-hiz", action="store_true")

    p_ocp = sub.add_parser("ocp", help="Configure over-current cutoff: off | <mA>")
    p_ocp.add_argument("limit", help="mA limit or 'off'")
    p_ocp.add_argument("--delay", type=int, default=2, help="Trip delay in ms")

    p_mux = sub.add_parser("mux", help="Set D+/D- mux: hiz | usb | uart")
    p_mux.add_argument("mode", choices=sorted(MUX_MAP.keys()))
    p_mux.add_argument("--baud", type=int, default=115200)

    p_rng = sub.add_parser("range", help="Set shunt range: auto | ua | ma | a")
    p_rng.add_argument("mode", choices=sorted(RANGE_MAP.keys()))

    p_meas = sub.add_parser("measure", help="Stream and compute current/power stats")
    p_meas.add_argument("--seconds", type=float, default=2.0)
    p_meas.add_argument("--rate", choices=["1k", "10k"], default="1k")
    p_meas.add_argument("--json", action="store_true")

    p_rec = sub.add_parser("record", help="Record waveform stream to CSV")
    p_rec.add_argument("seconds", type=float)
    p_rec.add_argument("-o", "--output", type=Path, required=True)
    p_rec.add_argument("--rate", choices=["1k", "10k"], default="10k")

    p_bb = sub.add_parser("blackbox", help="Fetch 10-minute on-chip history")
    p_bb.add_argument("-o", "--output", type=Path)
    p_bb.add_argument("--clear", action="store_true")
    p_bb.add_argument("--json", action="store_true")

    p_cal = sub.add_parser("cal", help="Zero or reset calibration in Flash")
    p_cal.add_argument("action", choices=["zero", "reset"])

    p_led = sub.add_parser("led", help="Set status LED brightness (0..100)")
    p_led.add_argument("brightness", type=int)

    sub.add_parser("bootloader", help="Reboot into USBHS Bootloader")

    p_fl = sub.add_parser("flash", help="Reboot to Bootloader, flash .bin, and boot App")
    p_fl.add_argument("bin", type=Path)

    args = p.parse_args()

    if args.cmd == "flash":
        # Try rebooting running App into Bootloader first (ignore if already in Bootloader)
        dev = AmpCatUSB()
        try:
            if dev.open(wait=False):
                try:
                    dev.cmd(CMD_ENTER_BOOTLOADER, timeout_ms=500)
                    time.sleep(0.5)
                except Exception:
                    pass
        finally:
            dev.close()
        flash_script = Path(__file__).resolve().parent / "flash_usb.py"
        rc = subprocess.call([sys.executable, str(flash_script), "flash", str(args.bin), "--wait"])
        sys.exit(rc)

    dev = AmpCatUSB()
    try:
        if not dev.open(wait=True, timeout_s=5.0):
            print("ERROR: AmpCat USB device not found.", file=sys.stderr)
            sys.exit(1)

        if args.cmd == "info":
            info = get_info(dev)
            if args.json:
                print(json.dumps(info, indent=2))
            else:
                print(f"AmpCat FW v{info['fw_version']} (HW v{info['hw_version']}) | {info['usb_speed']}")
                print(f"  Chip / UID   : {info['chip_id']} / {info['uid']}")
                print(f"  Attach / Mux : {info['attach_state']} | {info['mux_mode']} (Auto-5V={'ON' if info['auto_policy'] else 'OFF'})")
                print(f"  Power / OCP  : {info['vout_mode']} | OCP={'ON' if info['ocp_enabled'] else 'OFF'} {info['ocp_limit_ma']}mA/{info['ocp_delay_ms']}ms {'[TRIPPED!]' if info['ocp_tripped'] else ''}")
                print(f"  Live Reading : {fmt_current_ua(info['current_ua'])} @ {info['vbus_v']:.3f} V ({info['power_mw']:.2f} mW) | Range={info['range_active']} (Lock={info['range_lock']})")
                print(f"  VDDA / Cal   : {info['vdda_v']:.4f} V | Cal={'Saved' if info['cal_saved'] else 'Factory'} | Blackbox={info['blackbox_seconds']}s")
        elif args.cmd == "power":
            m = VOUT_MAP[args.mode]
            auto_b = 0xFF if args.auto is None else args.auto
            dev.cmd(CMD_SET_VOUT_MODE, bytes([m, auto_b]))
            time.sleep(0.06)
            info = get_info(dev)
            print(f"Power -> {info['vout_mode']} | VBUS={info['vbus_v']:.3f} V | I={fmt_current_ua(info['current_ua'])}")
        elif args.cmd == "reboot-dut":
            dev.cmd(CMD_PULSE_COLD_REBOOT, struct.pack("<HB", args.off_ms, 0 if args.no_hiz else 1), timeout_ms=args.off_ms + 3000)
            print(f"Cold reboot complete ({args.off_ms} ms off).")
        elif args.cmd == "ocp":
            if args.limit.lower() == "off":
                dev.cmd(CMD_SET_OCP_CONFIG, struct.pack("<BHH", 0, 3000, args.delay))
                print("OCP disabled.")
            else:
                ma = int(args.limit)
                dev.cmd(CMD_SET_OCP_CONFIG, struct.pack("<BHH", 1, ma, args.delay))
                print(f"OCP enabled: {ma} mA (delay {args.delay} ms).")
        elif args.cmd == "mux":
            m = MUX_MAP[args.mode]
            dev.cmd(CMD_SET_DATA_MUX, struct.pack("<BI", m, args.baud))
            print(f"Data mux -> {MUX_NAMES[m]}")
        elif args.cmd == "range":
            m = RANGE_MAP[args.mode]
            dev.cmd(CMD_SET_RANGE_MODE, bytes([m]))
            print(f"Range -> {RANGE_NAMES[m]}")
        elif args.cmd == "measure":
            rm = 2 if args.rate == "10k" else 1
            st = collect_stream(dev, args.seconds, rm)
            if args.json:
                print(json.dumps(st, indent=2))
            else:
                print(f"Captured {st['samples']} samples @ {st['rate_hz']} Hz ({st['duration_s']}s, dropped={st['dropped_packets']}):")
                print(f"  Voltage : {st['voltage_v']:.3f} V")
                print(f"  Current : avg={fmt_current_ua(st['avg_ua'])}  min={fmt_current_ua(st['min_ua'])}  max={fmt_current_ua(st['max_ua'])}")
                print(f"  Power   : {st['avg_power_mw']:.2f} mW  |  Charge={st['charge_mah']*1000:.2f} uAh  Energy={st['energy_mwh']*1000:.2f} uWh")
        elif args.cmd == "record":
            rm = 2 if args.rate == "10k" else 1
            st = collect_stream(dev, args.seconds, rm, csv_path=args.output)
            print(f"Saved {st['samples']} samples to {args.output} (avg={fmt_current_ua(st['avg_ua'])}, dropped={st['dropped_packets']})")
        elif args.cmd == "blackbox":
            if args.clear:
                dev.cmd(CMD_CLEAR_BLACKBOX)
                print("Blackbox cleared.")
            else:
                rows = fetch_blackbox(dev)
                if args.output:
                    with args.output.open("w", newline="") as f:
                        w = csv.DictWriter(f, fieldnames=["sec_ago", "min_ua", "avg_ua", "max_ua", "vbus_v"])
                        w.writeheader()
                        w.writerows(rows)
                    print(f"Saved {len(rows)}s blackbox history to {args.output}")
                elif args.json:
                    print(json.dumps(rows, indent=2))
                else:
                    print(f"Blackbox entries: {len(rows)}s")
                    for r in rows[-15:]:
                        print(f"  -{r['sec_ago']:3d}s | {r['vbus_v']:5.3f}V | min={fmt_current_ua(r['min_ua']):>10s} avg={fmt_current_ua(r['avg_ua']):>10s} max={fmt_current_ua(r['max_ua']):>10s}")
        elif args.cmd == "cal":
            if args.action == "zero":
                p = dev.cmd(CMD_CALIBRATE_ZERO, timeout_ms=5000)
                zl, zm, zh = struct.unpack("<fff", p[:12])
                print(f"Zero calibration saved: low={zl:+.3f}mV mid={zm:+.3f}mV high={zh:+.3f}mV")
            else:
                dev.cmd(CMD_RESET_CAL)
                print("Calibration reset to factory defaults.")
        elif args.cmd == "led":
            br = max(0, min(100, args.brightness))
            dev.cmd(CMD_SET_LED, bytes([br, 0, 0, 0, 0]))
            print(f"LED brightness -> {br}% (auto mode)")
        elif args.cmd == "bootloader":
            dev.cmd(CMD_ENTER_BOOTLOADER)
            print("Rebooting into USBHS Bootloader...")
    finally:
        dev.close()


if __name__ == "__main__":
    main()
