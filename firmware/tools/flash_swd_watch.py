#!/usr/bin/env python3
"""Continuously watch WCH-LinkE SWD and immediately flash AmpCat USBHS Bootloader
the moment SWDIO (TP2) + SWCLK (TP3) + GND make contact.

After flashing, verifies that AmpCat Bootloader enumerates on USB (4348:55e0)
and responds to BL_CMD_INFO so you know it is 100% safe to release the probes.
"""

import argparse
import subprocess
import sys
import time
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
DEFAULT_BIN = SCRIPT_DIR.parent / "bootloader" / "build" / "ampcat_bootloader.bin"


def verify_usb_bootloader(timeout_s: float = 8.0) -> bool:
    sys.path.insert(0, str(SCRIPT_DIR))
    import flash_usb

    print("\nWaiting for AmpCat Bootloader to enumerate on USB (4348:55e0)...", flush=True)
    dev = flash_usb.LibUSBDevice()
    try:
        if not dev.open(wait=True, timeout_s=timeout_s):
            return False
        info = flash_usb.get_info(dev)
        print("\n=== USB BOOTLOADER VERIFIED ALIVE! ===", flush=True)
        flash_usb.print_info(info)
        return True
    except Exception as e:
        print(f"USB verification error: {e}", flush=True)
        return False
    finally:
        dev.close()


def main():
    parser = argparse.ArgumentParser(description="Auto-flash AmpCat Bootloader on SWD contact")
    parser.add_argument("bin", nargs="?", type=Path, default=DEFAULT_BIN)
    parser.add_argument("--speed", choices=["low", "medium", "high"], default="low")
    parser.add_argument("--interval", type=float, default=0.25)
    args = parser.parse_args()

    if not args.bin.is_file():
        print(f"ERROR: Bootloader binary not found: {args.bin}", file=sys.stderr)
        sys.exit(1)

    size = args.bin.stat().st_size
    print("============================================================", flush=True)
    print(" AmpCat SWD Auto-Flash Watcher (CH32V305GBU6)", flush=True)
    print("============================================================", flush=True)
    print(f" Binary : {args.bin} ({size} bytes)", flush=True)
    print(f" Speed  : {args.speed}", flush=True)
    print(" Pins   : TP2 = SWDIO, TP3 = SWCLK, GND = J2/J1 USB-C shell (or TP5)", flush=True)
    print(" Status : Polling WCH-LinkE... touch TP2 & TP3 steadily!", flush=True)
    print("------------------------------------------------------------", flush=True)

    cmd = [
        "wlink",
        "--chip", "CH32V30X",
        "--speed", args.speed,
        "flash",
        "--erase",
        "--address", "0x08000000",
        str(args.bin),
    ]

    attempt = 0
    last_err = ""
    while True:
        attempt += 1
        try:
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=10)
        except subprocess.TimeoutExpired:
            print(f"\n[{attempt}] wlink timed out, retrying...", flush=True)
            time.sleep(args.interval)
            continue

        if proc.returncode == 0:
            print("\a", end="", flush=True)
            print(f"\n[Attempt #{attempt}] SWD FLASH SUCCEEDED!", flush=True)
            if proc.stdout.strip():
                print(proc.stdout.strip(), flush=True)
            if proc.stderr.strip():
                print(proc.stderr.strip(), flush=True)

            # Immediately verify USB enumeration!
            if verify_usb_bootloader(timeout_s=8.0):
                print("\a\nALL DONE! You can release the SWD wires permanently.", flush=True)
                sys.exit(0)
            else:
                print(
                    "\nWARNING: SWD flash reported OK, but USB 4348:55e0 did not enumerate within 8s.",
                    flush=True,
                )
                print("Check if AmpCat is plugged into USB-C, or run:", flush=True)
                print("  python3 firmware/tools/flash_usb.py info --wait", flush=True)
                sys.exit(0)

        raw = (proc.stderr or proc.stdout).strip()
        err_lines = [ln.strip() for ln in raw.splitlines() if ln.strip() and "Connected to WCH-Link" not in ln]
        short_err = " ".join(err_lines[:2]) if err_lines else f"rc={proc.returncode}"
        if "0x55" in raw:
            short_err = "target not detected (check power + GND + SWDIO/SWCLK)"
        if short_err != last_err or attempt % 16 == 0:
            ts = time.strftime("%H:%M:%S")
            print(f"[{ts}] Waiting for SWD contact (#{attempt}): {short_err}", flush=True)
            last_err = short_err

        time.sleep(args.interval)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nStopped by user.")
        sys.exit(130)
