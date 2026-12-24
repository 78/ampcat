#!/usr/bin/env python3
"""Generate web/public/firmware/manifest.json and copy ampcat_firmware.bin for WebUSB OTA."""

from __future__ import annotations

import datetime as dt
import json
import re
import shutil
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROTO_H = ROOT / "firmware" / "app" / "protocol.h"
BIN_SRC = ROOT / "firmware" / "app" / "build" / "ampcat_firmware.bin"
OUT_DIR = ROOT / "web" / "public" / "firmware"


def parse_fw_version(proto_path: Path) -> int:
    text = proto_path.read_text(encoding="utf-8")
    m = re.search(r"#define\s+AMPCAT_FW_VERSION\s+0x([0-9A-Fa-f]+)u?", text)
    if not m:
        raise RuntimeError(f"AMPCAT_FW_VERSION not found in {proto_path}")
    return int(m.group(1), 16)


def main() -> int:
    if not BIN_SRC.is_file():
        print(f"ERROR: firmware binary not found: {BIN_SRC}", file=sys.stderr)
        return 1

    ver_code = parse_fw_version(PROTO_H)
    ver_str = f"{ver_code >> 8}.{(ver_code & 0xFF):02d}"
    data = BIN_SRC.read_bytes()
    crc32 = zlib.crc32(data) & 0xFFFFFFFF

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    bin_dst = OUT_DIR / "ampcat_firmware.bin"
    shutil.copy2(BIN_SRC, bin_dst)

    manifest = {
        "version": ver_str,
        "versionCode": ver_code,
        "file": "ampcat_firmware.bin",
        "size": len(data),
        "crc32": f"0x{crc32:08X}",
        "crc32Int": crc32,
        "builtAt": dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "notes": "USB 设备名称简化为 AmpCat，插入设备后可从 WebUSB 通知直接打开 https://ampcat.io/monitor/",
    }
    (OUT_DIR / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    print(f"Generated OTA bundle: v{ver_str} ({len(data)} bytes, CRC32=0x{crc32:08X}) -> {OUT_DIR}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
