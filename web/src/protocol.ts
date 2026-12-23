export const AMPCAT_VID = 0x4348;
export const AMPCAT_PID = 0x55e0;

export const EP_CTRL_OUT = 1;
export const EP_CTRL_IN = 1;
export const EP_STREAM_IN = 2;

export const CTRL_REQ_M0 = 0xaa;
export const CTRL_REQ_M1 = 0x55;
export const CTRL_RSP_M0 = 0xaa;
export const CTRL_RSP_M1 = 0x56;

export const CMD = {
  GET_INFO: 0x01,
  GET_BLACKBOX: 0x02,
  SET_STREAM: 0x03,
  CALIBRATE_ZERO: 0x04,
  CALIBRATE_GAIN: 0x05,
  SET_LED: 0x06,
  CLEAR_BLACKBOX: 0x07,
  SET_VOUT_MODE: 0x08,
  PULSE_COLD_REBOOT: 0x09,
  SET_OCP_CONFIG: 0x0a,
  SET_DATA_MUX: 0x0b,
  UART_TX_DATA: 0x0c,
  SET_RANGE_MODE: 0x0d,
  RESET_CAL: 0x0e,
  GET_ADC_BLOCK: 0x0f,
  ENTER_BOOTLOADER: 0xf0,
} as const;

export const PKT_MAGIC_STREAM = 0xac01;
export const PKT_MAGIC_EVENT = 0xac04;

export interface DeviceInfo {
  fwVersion: string;
  fwVersionCode: number;
  hwVersion: string;
  chipId: string;
  uid: string;
  vddaV: number;
  vbusV: number;
  currentUa: number;
  voutMode: number;
  autoPolicy: boolean;
  rangeMode: number;
  rangeLock: number;
  muxMode: number;
  attachState: number;
  ocpEnabled: boolean;
  ocpTripped: boolean;
  ocpLimitMa: number;
  ocpDelayMs: number;
  streamMode: number;
  ledBrightness: number;
  uartBaud: number;
  calSaved: boolean;
  usbHs: boolean;
  blackboxSeconds: number;
  uptimeMs: number;
}

export interface StreamPacket {
  seq: number;
  timestampMs: number;
  sampleRate: number;
  vbusV: number;
  vddaV: number;
  flags: number;
  voutMode: number;
  muxMode: number;
  attachState: number;
  ocpTripped: boolean;
  samplesUa: Float32Array;
  ranges: Uint8Array;
  settling?: Uint8Array;
}

export interface EventPacket {
  seq: number;
  timestampMs: number;
  eventType: number; // 0 = UART4_RX, 1 = SYSTEM
  text: string;
}

export interface BlackboxEntry {
  secAgo: number;
  minUa: number;
  avgUa: number;
  maxUa: number;
  vbusV: number;
}

export function decodeBlackboxCurrentUa(enc: number): number {
  const scale = (enc >> 14) & 0x03;
  const val = enc & 0x3fff;
  if (scale === 0) return val * 0.1;
  if (scale === 1) return val * 10.0;
  return val * 1000.0;
}

export function parseInfoPayload(buf: Uint8Array): DeviceInfo {
  const dv = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  const fw = dv.getUint16(0, true);
  const hw = dv.getUint16(2, true);
  const chipId = dv.getUint32(4, true);
  const uid0 = dv.getUint32(8, true);
  const uid1 = dv.getUint32(12, true);
  const uid2 = dv.getUint32(16, true);
  const vddaMv = dv.getUint16(20, true);
  const vbusMv = dv.getUint16(22, true);
  const i100na = dv.getInt32(24, true);

  const hex8 = (n: number) => n.toString(16).toUpperCase().padStart(8, '0');
  return {
    fwVersion: `${fw >> 8}.${(fw & 0xff).toString().padStart(2, '0')}`,
    fwVersionCode: fw,
    hwVersion: `${hw >> 8}.${(hw & 0xff).toString().padStart(2, '0')}`,
    chipId: `0x${hex8(chipId)}`,
    uid: `${hex8(uid2)}-${hex8(uid1)}-${hex8(uid0)}`,
    vddaV: vddaMv / 1000,
    vbusV: vbusMv / 1000,
    currentUa: i100na * 0.1,
    voutMode: dv.getUint8(28),
    autoPolicy: dv.getUint8(29) !== 0,
    rangeMode: dv.getUint8(30),
    rangeLock: dv.getUint8(31),
    muxMode: dv.getUint8(32),
    attachState: dv.getUint8(33),
    ocpEnabled: dv.getUint8(34) !== 0,
    ocpTripped: dv.getUint8(35) !== 0,
    ocpLimitMa: dv.getUint16(36, true),
    ocpDelayMs: dv.getUint16(38, true),
    streamMode: dv.getUint8(40),
    ledBrightness: dv.getUint8(41),
    uartBaud: dv.getUint32(42, true),
    calSaved: dv.getUint8(46) !== 0,
    usbHs: dv.getUint8(47) !== 0,
    blackboxSeconds: dv.getUint16(48, true),
    uptimeMs: dv.getUint32(50, true),
  };
}

export function parseAsyncPacket(data: DataView): { stream?: StreamPacket; event?: EventPacket } {
  if (data.byteLength < 10) return {};
  const magic = data.getUint16(0, true);

  if (magic === PKT_MAGIC_STREAM && data.byteLength >= 16) {
    const seq = data.getUint16(2, true);
    const timestampMs = data.getUint32(4, true);
    const sampleRate = data.getUint16(8, true);
    const vbusMv = data.getUint16(10, true);
    const vddaMv = data.getUint16(12, true);
    const flags = data.getUint8(14);
    const count = data.getUint8(15);

    const qualityOff = 16 + count * 4 + Math.ceil(count / 4);
    if (!count || count > 100 || (sampleRate !== 1000 && sampleRate !== 10000) || data.byteLength < qualityOff) return {};
    const hasQuality = data.byteLength >= qualityOff + Math.ceil(count / 8);
    if (data.byteLength > qualityOff && !hasQuality) return {};
    const settling = hasQuality ? new Uint8Array(count) : undefined;
    const samplesUa = new Float32Array(count);
    for (let i = 0; i < count; i++) {
      samplesUa[i] = data.getInt32(16 + i * 4, true) * 0.1;
    }
    const ranges = new Uint8Array(count);
    const rngOff = 16 + count * 4;
    for (let i = 0; i < count; i++) {
      if (settling) settling[i] = (data.getUint8(qualityOff + (i >> 3)) >> (i & 7)) & 1;
      const byteIdx = rngOff + (i >> 2);
      const b = data.getUint8(byteIdx);
      ranges[i] = (b >> ((i & 3) * 2)) & 0x03;
    }
    return {
      stream: {
        seq,
        timestampMs,
        sampleRate,
        vbusV: vbusMv / 1000,
        vddaV: vddaMv / 1000,
        flags,
        voutMode: flags & 0x03,
        muxMode: (flags >> 2) & 0x03,
        attachState: (flags >> 4) & 0x03,
        ocpTripped: (flags & 0x40) !== 0,
        samplesUa,
        ranges,
        settling,
      },
    };
  }

  if (magic === PKT_MAGIC_EVENT && data.byteLength >= 10) {
    const seq = data.getUint16(2, true);
    const timestampMs = data.getUint32(4, true);
    const eventType = data.getUint8(8);
    const len = Math.min(data.getUint8(9), data.byteLength - 10);
    const bytes = new Uint8Array(data.buffer, data.byteOffset + 10, len);
    const text = new TextDecoder().decode(bytes);
    return {
      event: { seq, timestampMs, eventType, text },
    };
  }

  return {};
}

export function fmtCurrent(ua: number): string {
  const a = Math.abs(ua);
  if (a < 1000) return `${ua.toFixed(1)} µA`;
  if (a < 1_000_000) return `${(ua / 1000).toFixed(2)} mA`;
  return `${(ua / 1_000_000).toFixed(3)} A`;
}

export function fmtPowerMw(mw: number): string {
  const a = Math.abs(mw);
  if (a < 1) return `${(mw * 1000).toFixed(1)} µW`;
  if (a < 1000) return `${mw.toFixed(2)} mW`;
  return `${(mw / 1000).toFixed(3)} W`;
}

export function fmtChargeUah(uah: number): string {
  if (Math.abs(uah) < 1000) return `${uah.toFixed(2)} µAh`;
  return `${(uah / 1000).toFixed(3)} mAh`;
}

export function fmtEnergyUwh(uwh: number): string {
  if (Math.abs(uwh) < 1000) return `${uwh.toFixed(2)} µWh`;
  return `${(uwh / 1000).toFixed(3)} mWh`;
}
