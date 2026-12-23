#!/usr/bin/env python3
"""AmpCat Bring-Up App control tool (LED, power rails, range PMOS, USB mux, 6-ch ADC diagnostics)."""

import argparse
import ctypes
import struct
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import flash_usb

APP_REQ_M0 = 0xAA
APP_REQ_M1 = 0x55
APP_RSP_M0 = 0xAA
APP_RSP_M1 = 0x56

APP_CMD_INFO = 0x01
APP_CMD_SET_LED = 0x10
APP_CMD_READ_DIAG = 0x11
APP_CMD_SET_POWER = 0x12
APP_CMD_SET_RANGE = 0x13
APP_CMD_SET_MUX = 0x14
APP_CMD_ENTER_BL = 0xF0

POWER_MAP = {"off": 0, "0": 0, "3.3": 1, "3v3": 1, "3.7": 2, "3v7": 2, "5": 3, "5.0": 3, "5v": 3}
POWER_NAMES = {0: "OFF (0V + QOD)", 1: "3.3V LDO (~3.27V)", 2: "3.7V LiPo (~3.68V)", 3: "5.0V Switch"}
RANGE_MAP = {"ua": 0, "low": 0, "ma": 1, "mid": 1, "a": 2, "high": 2}
RANGE_NAMES = {0: "uA (100R)", 1: "mA (1R, Q1 ON)", 2: "A (20mR, Q2 ON)"}
MUX_MAP = {"hiz": 0, "off": 0, "usb": 1, "uart": 2}
MUX_NAMES = {0: "Hi-Z (Pure Power)", 1: "USB 2.0 HS", 2: "UART4"}


def app_xfer(dev: flash_usb.LibUSBDevice, cmd: int, payload: bytes = b"") -> bytes:
    dev.seq = (dev.seq + 1) & 0xFF
    req = bytes([APP_REQ_M0, APP_REQ_M1, cmd, dev.seq]) + payload
    out_buf = (ctypes.c_ubyte * len(req)).from_buffer_copy(req)
    transferred = ctypes.c_int(0)
    rc = dev.lib.libusb_bulk_transfer(
        dev.handle, flash_usb.EP_OUT, out_buf, len(req), ctypes.byref(transferred), 2000
    )
    if rc != 0:
        raise RuntimeError(f"Bulk OUT failed: {dev._err(rc)}")
    in_buf = (ctypes.c_ubyte * 64)()
    rc = dev.lib.libusb_bulk_transfer(
        dev.handle, flash_usb.EP_IN, in_buf, 64, ctypes.byref(transferred), 2000
    )
    if rc != 0:
        raise RuntimeError(f"Bulk IN failed: {dev._err(rc)}")
    rsp = bytes(in_buf[: transferred.value])
    if len(rsp) < 5 or rsp[0] != APP_RSP_M0 or rsp[1] != APP_RSP_M1 or rsp[4] != 0:
        raise RuntimeError(f"Bad response (status={rsp[4] if len(rsp)>=5 else '?'}): {rsp.hex()}")
    return rsp[5:]


def read_diag(dev: flash_usb.LibUSBDevice):
    d = app_xfer(dev, APP_CMD_READ_DIAG)
    ilow, imid, ihigh, vadc, vref, vbias, cc_n, sbu_n, pwr, rng, mux = struct.unpack(
        "<HHHHHHBBBBB", d[:17]
    )
    vdda = (3.000 * 4095.0 / vref) if vref > 100 else 3.300
    mv = lambda raw: raw * vdda * 1000.0 / 4095.0
    vbus_sw = mv(vadc) * 2.0 / 1000.0
    vbias_mv = mv(vbias)
    # Estimate currents relative to VBIAS_88MV (INA186A2 gain = 50 V/V)
    i_ua = (mv(ilow) - vbias_mv) / (50.0 * 100.0) * 1e3      # uA (1 mV -> 0.2 uA)
    i_ma = (mv(imid) - vbias_mv) / (50.0 * 1.0)              # mA (1 mV -> 0.02 mA)
    i_a = (mv(ihigh) - vbias_mv) / (50.0 * 0.020) / 1000.0   # A  (1 mV -> 1 mA)
    return {
        "vdda": vdda,
        "vref_raw": vref,
        "vbias_mv": vbias_mv,
        "vbias_raw": vbias,
        "vbus_sw": vbus_sw,
        "vadc_raw": vadc,
        "ilow_mv": mv(ilow),
        "ilow_raw": ilow,
        "imid_mv": mv(imid),
        "imid_raw": imid,
        "ihigh_mv": mv(ihigh),
        "ihigh_raw": ihigh,
        "i_ua": i_ua,
        "i_ma": i_ma,
        "i_a": i_a,
        "cc_n": cc_n,
        "sbu_n": sbu_n,
        "pwr": pwr,
        "rng": rng,
        "mux": mux,
    }


def print_diag(r: dict):
    print(f"  Power / Range / Mux        : {POWER_NAMES.get(r['pwr'])} | {RANGE_NAMES.get(r['rng'])} | {MUX_NAMES.get(r['mux'])}")
    print(f"  VDDA (from REF3030=3.000V) : {r['vdda']:.4f} V  (raw={r['vref_raw']})")
    print(f"  VBIAS_88MV (PA7)           : {r['vbias_mv']:7.2f} mV (raw={r['vbias_raw']})")
    print(f"  VBUS_SW    (PA5 x2)        : {r['vbus_sw']:7.3f} V  (raw={r['vadc_raw']})")
    print(f"  IADC_LOW   (PC2, 100R)     : {r['ilow_mv']:7.2f} mV (raw={r['ilow_raw']:4d}) -> {r['i_ua']:+7.2f} uA")
    print(f"  IADC_MID   (PC3,   1R)     : {r['imid_mv']:7.2f} mV (raw={r['imid_raw']:4d}) -> {r['i_ma']:+7.3f} mA")
    print(f"  IADC_HIGH  (PA4, 20mR)     : {r['ihigh_mv']:7.2f} mV (raw={r['ihigh_raw']:4d}) -> {r['i_a']:+7.4f} A")
    print(f"  CC_ATTACH_N (PA8)          : {r['cc_n']} ({'ATTACHED' if r['cc_n'] == 0 else 'OPEN'})")
    print(f"  SBU_DET_N   (PC12)         : {r['sbu_n']} ({'CAT-TAIL LOW' if r['sbu_n'] == 0 else 'HIGH'})")


def main():
    p = argparse.ArgumentParser(description="AmpCat Bring-Up App CLI")
    sub = p.add_subparsers(dest="cmd", required=True)

    p_led = sub.add_parser("led", help="Set RGB LED (0..255)")
    p_led.add_argument("r", type=int)
    p_led.add_argument("g", type=int)
    p_led.add_argument("b", type=int)
    p_led.add_argument("--breathe", action="store_true")

    sub.add_parser("diag", help="Read 6-ch ADC & CC/SBU status")

    p_pwr = sub.add_parser("power", help="Set power output: off | 3.3 | 3.7 | 5.0")
    p_pwr.add_argument("mode", choices=sorted(POWER_MAP.keys()))

    p_rng = sub.add_parser("range", help="Set shunt range: ua | ma | a")
    p_rng.add_argument("mode", choices=sorted(RANGE_MAP.keys()))

    p_mux = sub.add_parser("mux", help="Set data mux: hiz | usb | uart")
    p_mux.add_argument("mode", choices=sorted(MUX_MAP.keys()))

    sub.add_parser("selftest", help="Sweep 0V -> 3.3V -> 3.7V -> 5.0V -> 0V (no-load rail & QOD test)")
    sub.add_parser("bootloader", help="Reboot App into USB Bootloader")

    args = p.parse_args()
    dev = flash_usb.LibUSBDevice()
    try:
        if not dev.open(wait=True, timeout_s=5.0):
            print("ERROR: AmpCat BringUp device not found.", file=sys.stderr)
            sys.exit(1)

        if args.cmd == "led":
            mode = 1 if args.breathe else 0
            app_xfer(dev, APP_CMD_SET_LED, bytes([args.r & 0xFF, args.g & 0xFF, args.b & 0xFF, mode]))
            print(f"LED set to RGB({args.r}, {args.g}, {args.b}) mode={mode}")
        elif args.cmd == "diag":
            print_diag(read_diag(dev))
        elif args.cmd == "power":
            m = POWER_MAP[args.mode]
            app_xfer(dev, APP_CMD_SET_POWER, bytes([m]))
            time.sleep(0.08)
            r = read_diag(dev)
            print(f"Power -> {POWER_NAMES[m]}, VBUS_SW = {r['vbus_sw']:.3f} V")
        elif args.cmd == "range":
            m = RANGE_MAP[args.mode]
            app_xfer(dev, APP_CMD_SET_RANGE, bytes([m]))
            print(f"Range -> {RANGE_NAMES[m]}")
        elif args.cmd == "mux":
            m = MUX_MAP[args.mode]
            app_xfer(dev, APP_CMD_SET_MUX, bytes([m]))
            print(f"Mux -> {MUX_NAMES[m]}")
        elif args.cmd == "selftest":
            print("=== AmpCat v1.0 Power Rail & QOD Sweep (No-Load) ===")
            for m in (0, 1, 2, 3, 0):
                t0 = time.monotonic()
                app_xfer(dev, APP_CMD_SET_POWER, bytes([m]))
                dt_ms = (time.monotonic() - t0) * 1000.0
                time.sleep(0.08)
                r = read_diag(dev)
                print(
                    f"  {POWER_NAMES[m]:18s} | sw={dt_ms:5.1f}ms | VBUS_SW={r['vbus_sw']:5.3f}V | "
                    f"VBIAS={r['vbias_mv']:5.2f}mV | I_uA={r['i_ua']:+6.2f}uA | I_mA={r['i_ma']:+6.3f}mA | I_A={r['i_a']:+6.4f}A"
                )
        elif args.cmd == "bootloader":
            app_xfer(dev, APP_CMD_ENTER_BL)
            print("Rebooting into AmpCat Bootloader...")
    finally:
        dev.close()


if __name__ == "__main__":
    main()
