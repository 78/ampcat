#!/usr/bin/env python3
"""AmpCat USBHS Bootloader host tool (zero external deps, uses system libusb-1.0).

Usage:
  python3 firmware/tools/flash_usb.py info [--wait]
  python3 firmware/tools/flash_usb.py flash <app.bin> [--wait] [--no-boot]
  python3 firmware/tools/flash_usb.py boot [--wait]
  python3 firmware/tools/flash_usb.py reboot [--wait]
"""

import argparse
import ctypes
import ctypes.util
import struct
import sys
import time
import zlib
from pathlib import Path

VID = 0x4348
PID = 0x55E0
EP_OUT = 0x02
EP_IN = 0x82
IFACE = 0

BL_REQ_MAGIC0 = 0xAC
BL_REQ_MAGIC1 = 0xB0
BL_RSP_MAGIC0 = 0xAC
BL_RSP_MAGIC1 = 0xB1

BL_CMD_INFO = 0x01
BL_CMD_ERASE = 0x02
BL_CMD_WRITE = 0x03
BL_CMD_COMMIT = 0x04
BL_CMD_BOOT = 0x05
BL_CMD_READ = 0x06
BL_CMD_REBOOT = 0x07

ERR_NAMES = {
    0: "OK",
    1: "ERR_BAD_CMD",
    2: "ERR_RANGE",
    3: "ERR_ALIGN",
    4: "ERR_FLASH",
    5: "ERR_CRC",
    6: "ERR_NO_APP",
}

STAY_FLAGS = {
    1: "NO_APP",
    2: "MAILBOX",
    4: "BOOT_FAILS",
    8: "HOST_STAY",
}


class LibUSBDevice:
    def __init__(self, vid=VID, pid=PID):
        lib_name = ctypes.util.find_library("usb-1.0") or "libusb-1.0.so.0"
        self.lib = ctypes.CDLL(lib_name)

        self.lib.libusb_init.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
        self.lib.libusb_init.restype = ctypes.c_int

        self.lib.libusb_exit.argtypes = [ctypes.c_void_p]
        self.lib.libusb_exit.restype = None

        self.lib.libusb_open_device_with_vid_pid.argtypes = [
            ctypes.c_void_p,
            ctypes.c_uint16,
            ctypes.c_uint16,
        ]
        self.lib.libusb_open_device_with_vid_pid.restype = ctypes.c_void_p

        self.lib.libusb_close.argtypes = [ctypes.c_void_p]
        self.lib.libusb_close.restype = None

        self.lib.libusb_claim_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.lib.libusb_claim_interface.restype = ctypes.c_int

        self.lib.libusb_release_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.lib.libusb_release_interface.restype = ctypes.c_int

        self.lib.libusb_set_auto_detach_kernel_driver.argtypes = [
            ctypes.c_void_p,
            ctypes.c_int,
        ]
        self.lib.libusb_set_auto_detach_kernel_driver.restype = ctypes.c_int

        self.lib.libusb_bulk_transfer.argtypes = [
            ctypes.c_void_p,
            ctypes.c_ubyte,
            ctypes.POINTER(ctypes.c_ubyte),
            ctypes.c_int,
            ctypes.POINTER(ctypes.c_int),
            ctypes.c_uint,
        ]
        self.lib.libusb_bulk_transfer.restype = ctypes.c_int

        self.lib.libusb_error_name.argtypes = [ctypes.c_int]
        self.lib.libusb_error_name.restype = ctypes.c_char_p

        self.vid = vid
        self.pid = pid
        self.ctx = ctypes.c_void_p()
        self.handle = None
        self.seq = 0

        rc = self.lib.libusb_init(ctypes.byref(self.ctx))
        if rc != 0:
            raise RuntimeError(f"libusb_init failed: {self._err(rc)}")

    def _err(self, rc: int) -> str:
        name = self.lib.libusb_error_name(rc)
        return f"{rc} ({name.decode() if name else '?'})"

    def open(self, wait: bool = False, timeout_s: float = 30.0) -> bool:
        deadline = time.monotonic() + timeout_s
        while True:
            h = self.lib.libusb_open_device_with_vid_pid(self.ctx, self.vid, self.pid)
            if h:
                self.handle = h
                self.lib.libusb_set_auto_detach_kernel_driver(self.handle, 1)
                rc = self.lib.libusb_claim_interface(self.handle, IFACE)
                if rc != 0:
                    self.lib.libusb_close(self.handle)
                    self.handle = None
                    if not wait or time.monotonic() >= deadline:
                        raise RuntimeError(f"libusb_claim_interface failed: {self._err(rc)}")
                    time.sleep(0.05)
                    continue
                return True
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

    def xfer(self, cmd: int, payload: bytes = b"", timeout_ms: int = 3000) -> bytes:
        self.seq = (self.seq + 1) & 0xFF
        req = bytes([BL_REQ_MAGIC0, BL_REQ_MAGIC1, cmd, self.seq]) + payload
        if len(req) > 64:
            raise ValueError(f"Request packet too large: {len(req)}")

        out_buf = (ctypes.c_ubyte * len(req)).from_buffer_copy(req)
        transferred = ctypes.c_int(0)
        rc = self.lib.libusb_bulk_transfer(
            self.handle, EP_OUT, out_buf, len(req), ctypes.byref(transferred), timeout_ms
        )
        if rc != 0 or transferred.value != len(req):
            raise RuntimeError(f"Bulk OUT failed: {self._err(rc)}, sent={transferred.value}")

        in_buf = (ctypes.c_ubyte * 64)()
        rc = self.lib.libusb_bulk_transfer(
            self.handle, EP_IN, in_buf, 64, ctypes.byref(transferred), timeout_ms
        )
        if rc != 0:
            raise RuntimeError(f"Bulk IN failed: {self._err(rc)}")

        rsp = bytes(in_buf[: transferred.value])
        if len(rsp) < 5 or rsp[0] != BL_RSP_MAGIC0 or rsp[1] != BL_RSP_MAGIC1:
            raise RuntimeError(f"Invalid response header: {rsp.hex()}")
        if rsp[2] != cmd or rsp[3] != self.seq:
            raise RuntimeError(f"Response mismatch: got cmd=0x{rsp[2]:02x} seq={rsp[3]}, expected 0x{cmd:02x}/{self.seq}")
        status = rsp[4]
        if status != 0:
            raise RuntimeError(f"Bootloader error 0x{status:02x} ({ERR_NAMES.get(status, 'UNKNOWN')})")
        return rsp[5:]


def get_info(dev: LibUSBDevice) -> dict:
    p = dev.xfer(BL_CMD_INFO)
    if len(p) < 41:
        raise RuntimeError(f"Short INFO payload: {len(p)} bytes")
    (
        bl_ver,
        app_base,
        app_max,
        page_size,
        chip_id,
        uid0,
        uid1,
        uid2,
        clk_hse,
        app_valid,
        stay_reason,
        app_size,
        app_crc,
    ) = struct.unpack("<HIIIIIIIBBBII", p[:41])
    reasons = [name for bit, name in STAY_FLAGS.items() if stay_reason & bit]
    return {
        "bl_ver": f"{bl_ver >> 8}.{bl_ver & 0xFF:02d}",
        "app_base": app_base,
        "app_max": app_max,
        "page_size": page_size,
        "chip_id": chip_id,
        "uid": f"{uid2:08X}-{uid1:08X}-{uid0:08X}",
        "clock": "HSE (8MHz crystal -> 96MHz)" if clk_hse else "HSI fallback (96MHz)",
        "app_valid": bool(app_valid),
        "stay_reason": ", ".join(reasons) if reasons else "WINDOW",
        "app_size": app_size,
        "app_crc": app_crc,
    }


def print_info(info: dict):
    print(f"  Bootloader : v{info['bl_ver']}")
    print(f"  Chip ID    : 0x{info['chip_id']:08X}")
    print(f"  Unique ID  : {info['uid']}")
    print(f"  Clock      : {info['clock']}")
    print(f"  App Region : 0x{info['app_base']:08X} (max {info['app_max'] // 1024} KB, page {info['page_size']} B)")
    print(f"  Stay Reason: {info['stay_reason']}")
    if info["app_valid"]:
        print(f"  App Status : VALID ({info['app_size']} bytes, CRC32=0x{info['app_crc']:08X})")
    else:
        print("  App Status : EMPTY / INVALID")


def flash_app(dev: LibUSBDevice, bin_path: Path, boot_after: bool):
    data = bin_path.read_bytes()
    if not data:
        raise RuntimeError("Binary file is empty")

    info = get_info(dev)
    print("Connected to AmpCat Bootloader:")
    print_info(info)

    app_base = info["app_base"]
    app_max = info["app_max"]
    page_size = info["page_size"]

    if len(data) > app_max:
        raise RuntimeError(f"Firmware too large: {len(data)} > {app_max} bytes")

    crc = zlib.crc32(data) & 0xFFFFFFFF
    erase_len = ((len(data) + page_size - 1) // page_size) * page_size

    t0 = time.monotonic()
    print(f"\n[1/3] Erasing {erase_len} bytes at 0x{app_base:08X}...")
    dev.xfer(BL_CMD_ERASE, struct.pack("<II", app_base, erase_len), timeout_ms=10000)

    print(f"[2/3] Writing {len(data)} bytes (CRC32=0x{crc:08X})...")
    offset = 0
    chunk_max = 55
    while offset < len(data):
        chunk = data[offset : offset + chunk_max]
        payload = struct.pack("<IB", app_base + offset, len(chunk)) + chunk
        dev.xfer(BL_CMD_WRITE, payload, timeout_ms=3000)
        offset += len(chunk)
        if offset % (4 * 1024) < chunk_max or offset == len(data):
            pct = offset * 100 // len(data)
            print(f"\r      Progress: {offset}/{len(data)} bytes ({pct}%)", end="", flush=True)
    print()

    print("[3/3] Verifying CRC32 and committing metadata...")
    rsp = dev.xfer(BL_CMD_COMMIT, struct.pack("<II", len(data), crc), timeout_ms=5000)
    (calc_crc,) = struct.unpack("<I", rsp[:4])
    elapsed = time.monotonic() - t0
    print(f"      Verified OK! Flash CRC32=0x{calc_crc:08X} in {elapsed:.2f}s")

    if boot_after:
        print("Booting into App...")
        dev.xfer(BL_CMD_BOOT, timeout_ms=2000)
        print("Done!")


def main():
    parser = argparse.ArgumentParser(description="AmpCat USBHS Bootloader Tool")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_info = sub.add_parser("info", help="Query bootloader and chip info")
    p_info.add_argument("--wait", action="store_true", help="Wait for bootloader device")
    p_info.add_argument("--timeout", type=float, default=30.0)

    p_flash = sub.add_parser("flash", help="Flash an App .bin image over USB")
    p_flash.add_argument("bin", type=Path, help="Path to app .bin linked at 0x00004000")
    p_flash.add_argument("--wait", action="store_true", help="Wait for bootloader device")
    p_flash.add_argument("--timeout", type=float, default=30.0)
    p_flash.add_argument("--no-boot", action="store_true", help="Stay in bootloader after flash")

    p_boot = sub.add_parser("boot", help="Jump to App immediately")
    p_boot.add_argument("--wait", action="store_true")
    p_boot.add_argument("--timeout", type=float, default=30.0)

    p_rst = sub.add_parser("reboot", help="Reset MCU")
    p_rst.add_argument("--wait", action="store_true")
    p_rst.add_argument("--timeout", type=float, default=30.0)

    args = parser.parse_args()
    dev = LibUSBDevice()
    try:
        if args.wait:
            print(f"Waiting for AmpCat Bootloader ({VID:04x}:{PID:04x})...")
        if not dev.open(wait=args.wait, timeout_s=args.timeout):
            print(f"ERROR: AmpCat Bootloader ({VID:04x}:{PID:04x}) not found.", file=sys.stderr)
            sys.exit(1)

        if args.cmd == "info":
            info = get_info(dev)
            print("Connected to AmpCat Bootloader:")
            print_info(info)
        elif args.cmd == "flash":
            flash_app(dev, args.bin, boot_after=not args.no_boot)
        elif args.cmd == "boot":
            dev.xfer(BL_CMD_BOOT)
            print("Booting into App...")
        elif args.cmd == "reboot":
            dev.xfer(BL_CMD_REBOOT)
            print("Rebooting MCU...")
    finally:
        dev.close()


if __name__ == "__main__":
    main()
