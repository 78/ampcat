import {
  AMPCAT_PID,
  AMPCAT_VID,
  type BlackboxEntry,
  CMD,
  CTRL_REQ_M0,
  CTRL_REQ_M1,
  CTRL_RSP_M0,
  CTRL_RSP_M1,
  decodeBlackboxCurrentUa,
  type DeviceInfo,
  EP_CTRL_IN,
  EP_CTRL_OUT,
  EP_STREAM_IN,
  type EventPacket,
  parseAsyncPacket,
  parseInfoPayload,
  type StreamPacket,
} from './protocol.ts';

/* Minimal WebUSB ambient types so tsc works without external @types packages */
export interface USBDeviceFilter {
  vendorId?: number;
  productId?: number;
}
export interface USBInTransferResult {
  data?: DataView;
  status: 'ok' | 'stall' | 'babble';
}
export interface USBOutTransferResult {
  bytesWritten: number;
  status: 'ok' | 'stall';
}
export interface USBDevice {
  vendorId: number;
  productId: number;
  deviceVersionMajor?: number;
  productName?: string;
  serialNumber?: string;
  opened: boolean;
  configuration: { configurationValue: number } | null;
  open(): Promise<void>;
  close(): Promise<void>;
  selectConfiguration(configurationValue: number): Promise<void>;
  claimInterface(interfaceNumber: number): Promise<void>;
  releaseInterface(interfaceNumber: number): Promise<void>;
  transferIn(endpointNumber: number, length: number): Promise<USBInTransferResult>;
  transferOut(endpointNumber: number, data: BufferSource): Promise<USBOutTransferResult>;
}
interface USB {
  getDevices(): Promise<USBDevice[]>;
  requestDevice(options: { filters: USBDeviceFilter[] }): Promise<USBDevice>;
  addEventListener(type: 'connect' | 'disconnect', listener: (ev: { device: USBDevice }) => void): void;
}
declare global {
  interface Navigator {
    usb?: USB;
  }
}

export class AmpCatWebUSB {
  private device: USBDevice | null = null;
  private seq = 0;
  private cmdChain: Promise<unknown> = Promise.resolve();
  private streaming = false;
  private manualDisconnect = false;

  public onStream?: (pkt: StreamPacket) => void;
  public onEvent?: (pkt: EventPacket) => void;
  public onDisconnect?: () => void;
  public onDeviceAvailable?: (dev: USBDevice) => void;

  private isAppDevice(d: USBDevice): boolean {
    if (d.vendorId !== AMPCAT_VID || d.productId !== AMPCAT_PID) return false;
    if (d.deviceVersionMajor !== undefined && d.deviceVersionMajor < 2) return false;
    if (d.productName && d.productName.toLowerCase().includes('bootloader')) return false;
    return true;
  }

  constructor() {
    if (navigator.usb) {
      navigator.usb.addEventListener('disconnect', (ev) => {
        if (this.device && ev.device === this.device) {
          this.streaming = false;
          this.device = null;
          this.onDisconnect?.();
        }
      });
      navigator.usb.addEventListener('connect', (ev) => {
        if (!this.manualDisconnect && !this.device && this.isAppDevice(ev.device)) {
          this.onDeviceAvailable?.(ev.device);
        }
      });
    }
  }

  public isSupported(): boolean {
    return typeof navigator.usb !== 'undefined';
  }

  public isConnected(): boolean {
    return this.device !== null && this.device.opened;
  }

  public getDeviceName(): string {
    return this.device?.productName?.trim() || 'AmpCat';
  }

  public async tryAutoReconnect(available?: USBDevice): Promise<boolean> {
    if (!navigator.usb || this.manualDisconnect) return false;
    const match = available ?? (await navigator.usb.getDevices()).find(d => this.isAppDevice(d));
    if (!match || !this.isAppDevice(match)) return false;
    await this.openDevice(match);
    return true;
  }

  public async connect(): Promise<boolean> {
    if (!navigator.usb) {
      throw new Error('当前浏览器不支持 WebUSB，请使用 Chrome 或 Edge 打开。');
    }
    this.manualDisconnect = false;
    let dev: USBDevice;
    try {
      dev = await navigator.usb.requestDevice({
        filters: [{ vendorId: AMPCAT_VID, productId: AMPCAT_PID }],
      });
    } catch (err) {
      // Only NotFoundError from the picker means the user made no selection.
      if (err instanceof Error && err.name === 'NotFoundError') return false;
      throw err;
    }
    if (!this.isAppDevice(dev)) {
      throw new Error('当前设备处于 Bootloader 模式，请等待进入正式固件后再连接。');
    }
    await this.openDevice(dev);
    return true;
  }

  private async openDevice(dev: USBDevice): Promise<void> {
    try {
      await dev.open();
      if (!dev.configuration) {
        await dev.selectConfiguration(1);
      }
      await dev.claimInterface(0);
    } catch (cause) {
      // Only close our handle. The interface may belong to another application.
      if (dev.opened) await dev.close().catch(() => {});
      const name = cause instanceof Error ? cause.name : '';
      if (name === 'NotFoundError') {
        throw new Error('设备已断开，请重新插入 AmpCat 后再试。', { cause });
      }
      if (name === 'SecurityError' || name === 'NotAllowedError') {
        throw new Error('无法访问 AmpCat。请检查 USB 访问权限，并确认其他浏览器或程序已断开连接。', { cause });
      }
      throw new Error(
        '无法连接 AmpCat，设备可能正被其他浏览器、标签页或程序占用。请在原窗口的设备菜单中选择「断开连接」，或关闭占用它的程序后重试。',
        { cause },
      );
    }
    this.device = dev;
    this.startReadLoop();
  }

  public async disconnect(): Promise<void> {
    this.manualDisconnect = true;
    this.streaming = false;
    const dev = this.device;
    this.device = null;
    if (dev) {
      try {
        await dev.releaseInterface(0);
      } catch {
        // ignore
      }
      try {
        await dev.close();
      } catch {
        // ignore
      }
    }
  }

  private startReadLoop(): void {
    if (this.streaming) return;
    this.streaming = true;
    const loop = async () => {
      while (this.streaming && this.device && this.device.opened) {
        try {
          const res = await this.device.transferIn(EP_STREAM_IN, 512);
          if (res.status === 'ok' && res.data && res.data.byteLength > 0) {
            const parsed = parseAsyncPacket(res.data);
            if (parsed.stream) this.onStream?.(parsed.stream);
            if (parsed.event) this.onEvent?.(parsed.event);
          }
        } catch {
          if (!this.streaming) break;
          await new Promise((r) => setTimeout(r, 80));
        }
      }
    };
    void loop();
  }

  public sendCommand(cmd: number, payload: Uint8Array = new Uint8Array(0)): Promise<Uint8Array> {
    const task = this.cmdChain.then(() => this.execCommand(cmd, payload));
    this.cmdChain = task.catch(() => undefined);
    return task;
  }

  private async execCommand(cmd: number, payload: Uint8Array): Promise<Uint8Array> {
    const dev = this.device;
    if (!dev || !dev.opened) {
      throw new Error('设备未连接');
    }
    this.seq = (this.seq + 1) & 0xff;
    const seq = this.seq;
    const req = new Uint8Array(4 + payload.length);
    req[0] = CTRL_REQ_M0;
    req[1] = CTRL_REQ_M1;
    req[2] = cmd;
    req[3] = seq;
    req.set(payload, 4);

    const outRes = await dev.transferOut(EP_CTRL_OUT, req);
    if (outRes.status !== 'ok') {
      throw new Error(`USB OUT 失败: ${outRes.status}`);
    }
    const inRes = await dev.transferIn(EP_CTRL_IN, 512);
    if (inRes.status !== 'ok' || !inRes.data || inRes.data.byteLength < 5) {
      throw new Error(`USB IN 失败: ${inRes.status}`);
    }
    const rsp = new Uint8Array(inRes.data.buffer, inRes.data.byteOffset, inRes.data.byteLength);
    if (rsp[0] !== CTRL_RSP_M0 || rsp[1] !== CTRL_RSP_M1) {
      throw new Error('响应帧头异常');
    }
    if (rsp[4] !== 0) {
      const errs: Record<number, string> = {
        1: '无效命令',
        2: '参数错误',
        3: '切轨残压放电超时（可能外部带电反灌），已保持安全关断',
        4: 'CC+SBU 异常故障锁死',
        5: 'Flash 写入失败',
      };
      throw new Error(errs[rsp[4]] ?? `设备错误码 ${rsp[4]}`);
    }
    return rsp.slice(5);
  }

  public async getInfo(): Promise<DeviceInfo> {
    return parseInfoPayload(await this.sendCommand(CMD.GET_INFO));
  }

  public async setStream(mode: 0 | 1 | 2): Promise<void> {
    await this.sendCommand(CMD.SET_STREAM, new Uint8Array([mode]));
  }

  public async setVoutMode(mode: number, autoPolicy = 0xff): Promise<void> {
    await this.sendCommand(CMD.SET_VOUT_MODE, new Uint8Array([mode, autoPolicy]));
  }

  public async coldReboot(offMs = 200, hizData = true): Promise<void> {
    const p = new Uint8Array(3);
    new DataView(p.buffer).setUint16(0, offMs, true);
    p[2] = hizData ? 1 : 0;
    await this.sendCommand(CMD.PULSE_COLD_REBOOT, p);
  }

  public async setOcp(enable: boolean, limitMa: number, delayMs = 2): Promise<void> {
    const p = new Uint8Array(5);
    p[0] = enable ? 1 : 0;
    const dv = new DataView(p.buffer);
    dv.setUint16(1, limitMa, true);
    dv.setUint16(3, delayMs, true);
    await this.sendCommand(CMD.SET_OCP_CONFIG, p);
  }

  public async setDataMux(mode: number, baud = 115200): Promise<void> {
    const p = new Uint8Array(5);
    p[0] = mode;
    new DataView(p.buffer).setUint32(1, baud, true);
    await this.sendCommand(CMD.SET_DATA_MUX, p);
  }

  public async setRangeMode(mode: number): Promise<void> {
    await this.sendCommand(CMD.SET_RANGE_MODE, new Uint8Array([mode]));
  }

  public async setLedBrightness(pct: number): Promise<void> {
    await this.sendCommand(CMD.SET_LED, new Uint8Array([pct, 0, 0, 0, 0]));
  }

  public async calibrateZero(): Promise<[number, number, number]> {
    const p = await this.sendCommand(CMD.CALIBRATE_ZERO);
    const dv = new DataView(p.buffer, p.byteOffset, p.byteLength);
    return [dv.getFloat32(0, true), dv.getFloat32(4, true), dv.getFloat32(8, true)];
  }

  public async sendUartTx(text: string): Promise<void> {
    const bytes = new TextEncoder().encode(text);
    await this.sendCommand(CMD.UART_TX_DATA, bytes);
  }

  public setAutoReconnect(enabled: boolean): void {
    this.manualDisconnect = !enabled;
  }

  public async enterBootloader(): Promise<void> {
    this.manualDisconnect = true;
    try {
      await this.setStream(0);
    } catch {
      // ignore
    }
    try {
      await this.sendCommand(CMD.ENTER_BOOTLOADER);
    } catch {
      // MCU resets immediately upon acking ENTER_BOOTLOADER
    }
    await this.disconnect();
  }

  public async getBlackbox(): Promise<BlackboxEntry[]> {
    const entries: BlackboxEntry[] = [];
    let idx = 0;
    while (true) {
      const req = new Uint8Array(4);
      const rdv = new DataView(req.buffer);
      rdv.setUint16(0, idx, true);
      rdv.setUint16(2, 60, true);
      const p = await this.sendCommand(CMD.GET_BLACKBOX, req);
      const dv = new DataView(p.buffer, p.byteOffset, p.byteLength);
      const total = dv.getUint16(0, true);
      const count = dv.getUint16(2, true);
      for (let i = 0; i < count; i++) {
        const off = 4 + i * 8;
        entries.push({
          secAgo: total - (idx + i) - 1,
          minUa: decodeBlackboxCurrentUa(dv.getUint16(off, true)),
          avgUa: decodeBlackboxCurrentUa(dv.getUint16(off + 2, true)),
          maxUa: decodeBlackboxCurrentUa(dv.getUint16(off + 4, true)),
          vbusV: dv.getUint16(off + 6, true) / 1000,
        });
      }
      idx += count;
      if (count === 0 || idx >= total) break;
    }
    return entries;
  }
}
