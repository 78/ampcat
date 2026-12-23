import { AMPCAT_PID, AMPCAT_VID } from './protocol';
import type { USBDevice } from './webusb';

const BL_EP_OUT = 2;
const BL_EP_IN = 2;
const BL_REQ_M0 = 0xac;
const BL_REQ_M1 = 0xb0;
const BL_RSP_M0 = 0xac;
const BL_RSP_M1 = 0xb1;

const BL_CMD_INFO = 0x01;
const BL_CMD_ERASE = 0x02;
const BL_CMD_WRITE = 0x03;
const BL_CMD_COMMIT = 0x04;
const BL_CMD_BOOT = 0x05;

const BL_ERR_NAMES: Record<number, string> = {
  1: 'BAD_CMD',
  2: 'OUT_OF_RANGE',
  3: 'BAD_ALIGN',
  4: 'FLASH_ERROR',
  5: 'CRC_MISMATCH',
  6: 'NO_VALID_APP',
};

export interface FirmwareManifest {
  version: string;
  versionCode: number;
  file: string;
  size: number;
  crc32: string;
  crc32Int: number;
  builtAt: string;
  notes?: string;
}

export interface OtaProgress {
  phase: 'reboot' | 'connect' | 'erase' | 'write' | 'verify' | 'boot' | 'done';
  message: string;
  percent: number;
}

export class NeedsBootloaderPickerError extends Error {
  constructor() {
    super('请在弹出窗口中选择 "AmpCat Bootloader" 以继续刷入固件。');
    this.name = 'NeedsBootloaderPickerError';
  }
}

/* Standard IEEE 802.3 CRC32 (matches Python zlib.crc32 and Bootloader Flash CRC32) */
const CRC32_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let k = 0; k < 8; k++) {
      c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    }
    t[i] = c >>> 0;
  }
  return t;
})();

export function computeCrc32(data: Uint8Array): number {
  let c = 0xffffffff;
  for (let i = 0; i < data.length; i++) {
    c = CRC32_TABLE[(c ^ data[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

export function isBootloaderDevice(d: USBDevice): boolean {
  if (d.vendorId !== AMPCAT_VID || d.productId !== AMPCAT_PID) return false;
  if (d.deviceVersionMajor !== undefined && d.deviceVersionMajor === 1) return true;
  if (d.productName && d.productName.toLowerCase().includes('bootloader')) return true;
  return false;
}

export async function fetchFirmwareManifest(): Promise<FirmwareManifest | null> {
  try {
    const res = await fetch(`./firmware/manifest.json?t=${Date.now()}`, { cache: 'no-store' });
    if (!res.ok) return null;
    const data = (await res.json()) as FirmwareManifest;
    if (!data || typeof data.versionCode !== 'number' || !data.file) return null;
    return data;
  } catch {
    return null;
  }
}

export async function fetchFirmwareBinary(manifest: FirmwareManifest): Promise<Uint8Array> {
  const res = await fetch(`./firmware/${manifest.file}?crc=${encodeURIComponent(manifest.crc32)}`, {
    cache: 'no-store',
  });
  if (!res.ok) {
    throw new Error(`下载固件失败 (HTTP ${res.status})`);
  }
  const buf = new Uint8Array(await res.arrayBuffer());
  if (buf.length !== manifest.size) {
    throw new Error(`固件大小校验失败 (${buf.length} != ${manifest.size})`);
  }
  const crc = computeCrc32(buf);
  if (crc !== (manifest.crc32Int >>> 0)) {
    throw new Error(`固件 CRC32 校验失败 (0x${crc.toString(16).toUpperCase()} != ${manifest.crc32})`);
  }
  return buf;
}

export async function waitForBootloaderDevice(timeoutMs = 5000): Promise<USBDevice> {
  if (!navigator.usb) {
    throw new Error('当前浏览器不支持 WebUSB');
  }
  const deadline = performance.now() + timeoutMs;
  while (performance.now() < deadline) {
    const devs = await navigator.usb.getDevices();
    const bl = devs.find((d) => isBootloaderDevice(d));
    if (bl) return bl;
    await new Promise((r) => setTimeout(r, 150));
  }
  throw new NeedsBootloaderPickerError();
}

export async function pickBootloaderDevice(): Promise<USBDevice> {
  if (!navigator.usb) {
    throw new Error('当前浏览器不支持 WebUSB');
  }
  const dev = await navigator.usb.requestDevice({
    filters: [{ vendorId: AMPCAT_VID, productId: AMPCAT_PID }],
  });
  if (!isBootloaderDevice(dev)) {
    throw new Error('选中的不是 Bootloader 设备，请确认设备已进入升级模式。');
  }
  return dev;
}

class BootloaderSession {
  private seq = 0;
  constructor(private dev: USBDevice) {}

  async open(): Promise<void> {
    await this.dev.open();
    if (!this.dev.configuration) {
      await this.dev.selectConfiguration(1);
    }
    await this.dev.claimInterface(0);
  }

  async close(): Promise<void> {
    try {
      await this.dev.releaseInterface(0);
    } catch {
      // ignore
    }
    try {
      await this.dev.close();
    } catch {
      // ignore
    }
  }

  async xfer(cmd: number, payload: Uint8Array = new Uint8Array(0)): Promise<Uint8Array> {
    this.seq = (this.seq + 1) & 0xff;
    const req = new Uint8Array(4 + payload.length);
    req[0] = BL_REQ_M0;
    req[1] = BL_REQ_M1;
    req[2] = cmd;
    req[3] = this.seq;
    req.set(payload, 4);

    const out = await this.dev.transferOut(BL_EP_OUT, req);
    if (out.status !== 'ok') {
      throw new Error(`Bootloader 发送失败 (${out.status})`);
    }
    const res = await this.dev.transferIn(BL_EP_IN, 64);
    if (res.status !== 'ok' || !res.data || res.data.byteLength < 5) {
      throw new Error(`Bootloader 应答异常 (${res.status})`);
    }
    const rsp = new Uint8Array(res.data.buffer, res.data.byteOffset, res.data.byteLength);
    if (rsp[0] !== BL_RSP_M0 || rsp[1] !== BL_RSP_M1 || rsp[2] !== cmd || rsp[3] !== this.seq) {
      throw new Error('Bootloader 帧头/序号不匹配');
    }
    if (rsp[4] !== 0) {
      const name = BL_ERR_NAMES[rsp[4]] ?? `0x${rsp[4].toString(16)}`;
      throw new Error(`Bootloader 返回错误: ${name}`);
    }
    return rsp.slice(5);
  }
}

export async function flashFirmwareToBootloader(
  blDev: USBDevice,
  bin: Uint8Array,
  onProgress: (p: OtaProgress) => void
): Promise<{ blVer: string; crcHex: string; elapsedSec: number }> {
  if (bin.length === 0) throw new Error('固件文件为空');

  const sess = new BootloaderSession(blDev);
  const t0 = performance.now();
  await sess.open();
  try {
    onProgress({ phase: 'connect', message: '已连接 Bootloader，读取分区信息…', percent: 5 });
    const info = await sess.xfer(BL_CMD_INFO);
    if (info.length < 14) throw new Error('Bootloader INFO 长度异常');
    const dv = new DataView(info.buffer, info.byteOffset, info.byteLength);
    const blVerRaw = dv.getUint16(0, true);
    const appBase = dv.getUint32(2, true);
    const appMax = dv.getUint32(6, true);
    const pageSize = dv.getUint32(10, true);
    const blVer = `${blVerRaw >> 8}.${(blVerRaw & 0xff).toString().padStart(2, '0')}`;

    if (bin.length > appMax) {
      throw new Error(`固件体积过大 (${bin.length} > ${appMax} B)`);
    }

    const crc = computeCrc32(bin);
    const eraseLen = Math.ceil(bin.length / pageSize) * pageSize;

    onProgress({
      phase: 'erase',
      message: `正在擦除应用区 (${(eraseLen / 1024).toFixed(1)} KB，保留校准区)…`,
      percent: 12,
    });
    const erasePl = new Uint8Array(8);
    const eraseDv = new DataView(erasePl.buffer);
    eraseDv.setUint32(0, appBase, true);
    eraseDv.setUint32(4, eraseLen, true);
    await sess.xfer(BL_CMD_ERASE, erasePl);

    const chunkMax = 55;
    let offset = 0;
    let lastReportPct = -1;
    while (offset < bin.length) {
      const len = Math.min(chunkMax, bin.length - offset);
      const pl = new Uint8Array(5 + len);
      const pdv = new DataView(pl.buffer);
      pdv.setUint32(0, appBase + offset, true);
      pdv.setUint8(4, len);
      pl.set(bin.subarray(offset, offset + len), 5);
      await sess.xfer(BL_CMD_WRITE, pl);
      offset += len;

      const pct = 15 + Math.floor((offset / bin.length) * 75);
      if (pct !== lastReportPct) {
        lastReportPct = pct;
        onProgress({
          phase: 'write',
          message: `正在写入固件 ${offset.toLocaleString()} / ${bin.length.toLocaleString()} B (${Math.round((offset / bin.length) * 100)}%)`,
          percent: pct,
        });
      }
    }

    onProgress({ phase: 'verify', message: '正在校验片内 Flash CRC32…', percent: 93 });
    const commitPl = new Uint8Array(8);
    const commitDv = new DataView(commitPl.buffer);
    commitDv.setUint32(0, bin.length, true);
    commitDv.setUint32(4, crc, true);
    const commitRsp = await sess.xfer(BL_CMD_COMMIT, commitPl);
    const calcCrc = new DataView(commitRsp.buffer, commitRsp.byteOffset, commitRsp.byteLength).getUint32(0, true);
    if (calcCrc !== crc) {
      throw new Error(`Flash CRC32 校验不一致 (0x${calcCrc.toString(16)} != 0x${crc.toString(16)})`);
    }

    onProgress({ phase: 'boot', message: '校验通过，正在启动新固件…', percent: 98 });
    try {
      await sess.xfer(BL_CMD_BOOT);
    } catch {
      // MCU resets immediately after acking BOOT, USB disconnect is expected
    }
    const elapsedSec = (performance.now() - t0) / 1000;
    return {
      blVer,
      crcHex: `0x${crc.toString(16).toUpperCase().padStart(8, '0')}`,
      elapsedSec,
    };
  } finally {
    await sess.close();
  }
}
