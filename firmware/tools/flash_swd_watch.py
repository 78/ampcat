#!/usr/bin/env python3
"""Continuously watch WCH-LinkE SWD and immediately flash AmpCat Bootloader v1.01
the moment SWDIO (TP2) + SWCLK (TP3) make contact.

Once SWD flashing finishes (~1.2s), you can release the probes immediately:
the script automatically detects AmpCat Bootloader on USB (4348:55e0),
flashes the latest Production App v1.01 over USB (~0.3s), and verifies it boots!
"""

import argparse
import subprocess
import sys
import time
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
DEFAULT_BL_BIN = SCRIPT_DIR.parent / "bootloader" / "build" / "ampcat_bootloader.bin"
DEFAULT_APP_BIN = SCRIPT_DIR.parent / "app" / "build" / "ampcat_firmware.bin"


def verify_and_flash_app_over_usb(app_bin: Path | None, timeout_s: float = 10.0) -> tuple[bool, str]:
    sys.path.insert(0, str(SCRIPT_DIR))
    import flash_usb

    print("\nWaiting for AmpCat Bootloader on USB (4348:55e0)...", flush=True)
    dev = flash_usb.LibUSBDevice()
    uid = ""
    try:
        if not dev.open(wait=True, timeout_s=timeout_s):
            return False, ""
        info = flash_usb.get_info(dev)
        uid = info["uid"]
        print("\n=== USB BOOTLOADER VERIFIED ALIVE! ===", flush=True)
        flash_usb.print_info(info)

        if app_bin and app_bin.is_file():
            print(f"\nFlashing Production App over USB: {app_bin.name}...", flush=True)
            flash_usb.flash_app(dev, app_bin, boot_after=True)
            return True, uid
        return True, uid
    except Exception as e:
        print(f"USB Bootloader step error: {e}", flush=True)
        return False, uid
    finally:
        dev.close()


def verify_app_alive(timeout_s: float = 6.0) -> dict | None:
    sys.path.insert(0, str(SCRIPT_DIR))
    import ampcat

    time.sleep(1.0)
    dev = ampcat.AmpCatUSB()
    try:
        if not dev.open(wait=True, timeout_s=timeout_s):
            return None
        return ampcat.get_info(dev)
    except Exception:
        return None
    finally:
        dev.close()


def flash_one_board(bl_bin: Path, app_bin: Path | None, speed: str, interval: float) -> bool:
    cmd = [
        "wlink",
        "--chip", "CH32V30X",
        "--speed", speed,
        "flash",
        "--erase",
        "--address", "0x08000000",
        str(bl_bin),
    ]

    attempt = 0
    last_err = ""
    while True:
        attempt += 1
        try:
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=10)
        except subprocess.TimeoutExpired:
            print(f"\n[{attempt}] wlink timed out, retrying...", flush=True)
            time.sleep(interval)
            continue

        if proc.returncode == 0:
            print("\a", end="", flush=True)
            print(f"\n[Attempt #{attempt}] SWD BOOTLOADER FLASH SUCCEEDED! You can release SWD probes now.", flush=True)
            if proc.stdout.strip():
                print(proc.stdout.strip(), flush=True)
            if proc.stderr.strip():
                print(proc.stderr.strip(), flush=True)

            if not app_bin:
                print("\a\nSWD Bootloader v1.01 flash complete! Safe to release probes.", flush=True)
                return True

            ok, uid = verify_and_flash_app_over_usb(app_bin, timeout_s=10.0)
            if not ok:
                print(
                    "\nWARNING: SWD Bootloader flashed OK, but USB 4348:55e0 did not enumerate within 10s.",
                    flush=True,
                )
                print("Make sure AmpCat is plugged into USB-C, then run:", flush=True)
                print("  python3 firmware/tools/flash_usb.py flash firmware/app/build/ampcat_firmware.bin --wait", flush=True)
                return True

            if app_bin and app_bin.is_file():
                app_info = verify_app_alive(timeout_s=6.0)
                if app_info:
                    print("\a", end="", flush=True)
                    print("\n=== FULL FACTORY FLASH COMPLETE! ===", flush=True)
                    print(f"  UID      : {app_info['uid']}", flush=True)
                    print(f"  Firmware : v{app_info['fw_version']} ({app_info['usb_speed']})", flush=True)
                    print(f"  VDDA     : {app_info['vdda_v']:.3f} V | VBUS: {app_info['vbus_v']:.3f} V", flush=True)
                else:
                    print(f"\nBootloader + App flashed OK (UID={uid}), App re-enumerating.", flush=True)
            else:
                print(f"\a\nBootloader v1.01 verified alive (UID={uid})!", flush=True)
            return True

        raw = (proc.stderr or proc.stdout).strip()
        err_lines = [ln.strip() for ln in raw.splitlines() if ln.strip() and "Connected to WCH-Link" not in ln]
        short_err = " ".join(err_lines[:2]) if err_lines else f"rc={proc.returncode}"
        if "0x55" in raw:
            short_err = "target not detected (check USB power + SWDIO/SWCLK contact)"
        elif "WCH-Link not found" in raw:
            short_err = "WCH-LinkE not plugged in yet"
        if short_err != last_err or attempt % 20 == 0:
            ts = time.strftime("%H:%M:%S")
            print(f"[{ts}] Waiting for SWD contact (#{attempt}): {short_err}", flush=True)
            last_err = short_err

        time.sleep(interval)


def main():
    parser = argparse.ArgumentParser(description="Auto-flash AmpCat Bootloader + App on SWD contact")
    parser.add_argument("bin", nargs="?", type=Path, default=DEFAULT_BL_BIN)
    parser.add_argument("--app", type=Path, default=DEFAULT_APP_BIN)
    parser.add_argument("--no-app", action="store_true", help="Only flash Bootloader over SWD, skip USB App flash")
    parser.add_argument("--batch", action="store_true", help="Keep watching continuously for multiple boards")
    parser.add_argument("--speed", choices=["low", "medium", "high"], default="low")
    parser.add_argument("--interval", type=float, default=0.25)
    args = parser.parse_args()

    if not args.bin.is_file():
        print(f"ERROR: Bootloader binary not found: {args.bin}", file=sys.stderr)
        sys.exit(1)

    app_bin = None if args.no_app else args.app
    size = args.bin.stat().st_size
    print("============================================================", flush=True)
    print(" AmpCat SWD Auto-Flash Watcher (CH32V305GBU6)", flush=True)
    print("============================================================", flush=True)
    print(f" Bootloader : {args.bin.name} ({size} bytes)", flush=True)
    if app_bin and app_bin.is_file():
        print(f" Auto App   : {app_bin.name} ({app_bin.stat().st_size} bytes, via USB after SWD)", flush=True)
    print(f" Speed      : {args.speed}", flush=True)
    print(" Pins       : TP2 = SWDIO, TP3 = SWCLK (USB provides 3V3 + GND)", flush=True)
    print(" Status     : Polling WCH-LinkE... touch TP2 & TP3 steadily!", flush=True)
    print("------------------------------------------------------------", flush=True)

    board_num = 0
    while True:
        board_num += 1
        flash_one_board(args.bin, app_bin, args.speed, args.interval)
        if not args.batch:
            sys.exit(0)
        print(f"\n--- Board #{board_num} done! Swap to next blank board (waiting 4s)... ---\n", flush=True)
        time.sleep(4.0)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nStopped by user.")
        sys.exit(130)
