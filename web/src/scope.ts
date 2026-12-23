import { BlackboxEntry, fmtCurrent, fmtPowerMw } from './protocol';

export interface ScopeMarker {
  sampleIndex: number;
  timestampMs: number;
  label: string;
  kind: 'sys' | 'uart';
}

export interface WindowStats {
  count: number;
  minUa: number;
  baselineUa: number;
  avgUa: number;
  maxUa: number;
  avgV: number;
  avgMw: number;
  dtSec: number;
  chargeUah: number;
  energyUwh: number;
  lastRange: number;
}

/* Hold a full 10 minutes (600 s) in browser RAM at any sample rate:
 *   1 kSPS  ->   600,000 samples (~5.4 MB)
 *   10 kSPS -> 6,000,000 samples (~56 MB)
 */
const CACHE_SECONDS = 600;
/* Level-1 lossless summary pyramid: 64 raw samples per block */
const BLOCK_SHIFT = 6; // 2^6 = 64
const BLOCK_SIZE = 1 << BLOCK_SHIFT;

const LOG_MIN_UA = 0.1;
const LOG_MAX_UA = 3_500_000;
const LOG_MIN = Math.log10(LOG_MIN_UA);
const LOG_MAX = Math.log10(LOG_MAX_UA);
const LOG_TICKS = [0.1, 1, 10, 100, 1000, 10_000, 100_000, 1_000_000, 3_000_000];

const PAD_L = 70;
const PAD_R = 18;
const PAD_T = 18;
const PAD_B = 30;

/* Eye-friendly Dark & Soft Paper Light canvas palettes */
interface ScopePalette {
  bg: string;
  grid: string;
  axis: string;
  envFill: string;
  envStroke: string;
  avgLine: string;
  selFill: string;
  selEdge: string;
  crosshair: string;
  markerUart: string;
  markerSys: string;
}

const PALETTE_DARK: ScopePalette = {
  bg: '#14171c',
  grid: '#21262e',
  axis: '#6f7c89',
  envFill: 'rgba(106, 156, 181, 0.13)',
  envStroke: 'rgba(106, 156, 181, 0.29)',
  avgLine: '#6a9cb5',
  selFill: 'rgba(128, 174, 198, 0.13)',
  selEdge: 'rgba(138, 184, 208, 0.48)',
  crosshair: 'rgba(191, 200, 209, 0.18)',
  markerUart: 'rgba(106, 156, 181, 0.40)',
  markerSys: 'rgba(184, 148, 88, 0.44)',
};

const PALETTE_LIGHT: ScopePalette = {
  bg: '#ffffff',
  grid: '#eff3f6',
  axis: '#768492',
  envFill: 'rgba(108, 176, 207, 0.14)',
  envStroke: 'rgba(108, 176, 207, 0.34)',
  avgLine: '#579ec0',
  selFill: 'rgba(108, 176, 207, 0.10)',
  selEdge: 'rgba(108, 176, 207, 0.50)',
  crosshair: 'rgba(31, 41, 51, 0.16)',
  markerUart: 'rgba(108, 176, 207, 0.45)',
  markerSys: 'rgba(184, 132, 44, 0.46)',
};

function fmtElapsedTick(sec: number, spanSec: number): string {
  const s = Math.max(0, sec);
  if (s < 0.0005) return '0s';
  if (spanSec < 1) {
    if (s < 1) return `${(s * 1000).toFixed(0)}ms`;
    if (s < 60) return `${s.toFixed(3)}s`;
    const m = Math.floor(s / 60);
    return `${m}m${(s - m * 60).toFixed(2).padStart(5, '0')}s`;
  }
  if (spanSec < 2) {
    if (s < 60) return `${s.toFixed(2)}s`;
    const m = Math.floor(s / 60);
    return `${m}m${(s - m * 60).toFixed(2).padStart(5, '0')}s`;
  }
  if (spanSec <= 30) {
    if (s < 60) return `${s.toFixed(1)}s`;
    const m = Math.floor(s / 60);
    return `${m}m${(s - m * 60).toFixed(1).padStart(4, '0')}s`;
  }
  if (s < 60) return `${Math.round(s)}s`;
  const m = Math.floor(s / 60);
  const rem = Math.round(s - m * 60);
  if (rem >= 60) return `${m + 1}m00s`;
  return `${m}m${rem.toString().padStart(2, '0')}s`;
}

function fmtElapsedExact(sec: number): string {
  const s = Math.max(0, sec);
  if (s < 1) return `${(s * 1000).toFixed(1)} ms`;
  if (s < 60) return `${s.toFixed(3)} s`;
  const m = Math.floor(s / 60);
  const rem = s - m * 60;
  return `${m}m ${rem.toFixed(2).padStart(5, '0')}s`;
}

function fmtTimeOffset(sec: number): string {
  const abs = Math.abs(sec);
  const sign = sec < -0.0005 ? '-' : '';
  if (abs < 0.0005) return '0s';
  if (abs < 1) return `${sign}${(abs * 1000).toFixed(0)}ms`;
  if (abs < 60) return `${sign}${abs < 10 ? abs.toFixed(1) : abs.toFixed(0)}s`;
  const m = Math.floor(abs / 60);
  const s = Math.round(abs % 60);
  return s === 0 ? `${sign}${m}m` : `${sign}${m}m${s}s`;
}

export class WaveformScope {
  private canvas: HTMLCanvasElement;
  private ctx: CanvasRenderingContext2D;
  private tooltip: HTMLElement;

  // Dynamically sized 10-minute ring buffer (Level 0) & Level-1 64-sample pyramid
  private maxBlocks = Math.ceil((1000 * CACHE_SECONDS) / BLOCK_SIZE);
  private maxSamples = this.maxBlocks * BLOCK_SIZE;
  private currUa = new Float32Array(this.maxSamples);
  private voltV = new Float32Array(this.maxSamples);
  private rngArr = new Uint8Array(this.maxSamples);

  private blkMin = new Float32Array(this.maxBlocks);
  private blkMax = new Float32Array(this.maxBlocks);
  private blkSum = new Float64Array(this.maxBlocks);
  private blkVSum = new Float64Array(this.maxBlocks);
  private blkCnt = new Uint8Array(this.maxBlocks);

  private totalWritten = 0;
  private sampleRate = 1000;

  private allocateBuffers(hz: number): void {
    const blocks = Math.ceil((Math.max(100, hz) * CACHE_SECONDS) / BLOCK_SIZE);
    const samples = blocks * BLOCK_SIZE;
    if (samples === this.maxSamples) return;
    this.maxBlocks = blocks;
    this.maxSamples = samples;
    this.currUa = new Float32Array(samples);
    this.voltV = new Float32Array(samples);
    this.rngArr = new Uint8Array(samples);
    this.blkMin = new Float32Array(blocks);
    this.blkMax = new Float32Array(blocks);
    this.blkSum = new Float64Array(blocks);
    this.blkVSum = new Float64Array(blocks);
    this.blkCnt = new Uint8Array(blocks);
  }

  // Defaults
  public logScale = false;
  public paused = false;
  public followLive = true;
  public toolMode: 'pan' | 'select' = 'pan';
  private pal: ScopePalette = PALETTE_DARK;

  public setDarkTheme(isDark: boolean): void {
    this.pal = isDark ? PALETTE_DARK : PALETTE_LIGHT;
  }
  private viewStart = 0;
  private viewSpanSec = 10;
  private viewSpan = 10_000;
  private smoothHead = 0;
  private lastFramePerfMs = 0;

  // Hysteresis-locked linear Y-axis ceiling (prevents scale jumping up/down!)
  private lockedLinMax = 500_000;
  private lowPeakSinceMs = 0;

  // Selection range
  private selStart: number | null = null;
  private selEnd: number | null = null;

  private markers: ScopeMarker[] = [];
  private blackbox: BlackboxEntry[] | null = null;

  // Interaction
  private dragging = false;
  private dragMode: 'pan' | 'select' = 'pan';
  private dragStartX = 0;
  private dragStartViewStart = 0;
  private hoverX: number | null = null;
  private lastStatsEmitMs = 0;

  public onWindowStats?: (win: WindowStats | null, sel: WindowStats | null) => void;
  public onSpanChanged?: (sec: number) => void;
  public onFollowLiveChanged?: (live: boolean) => void;

  public setFollowLive(live: boolean): void {
    if (this.followLive !== live) {
      this.followLive = live;
      this.onFollowLiveChanged?.(live);
    }
  }

  constructor(canvas: HTMLCanvasElement, tooltip: HTMLElement) {
    this.canvas = canvas;
    const c = canvas.getContext('2d');
    if (!c) throw new Error('Canvas2D unsupported');
    this.ctx = c;
    this.tooltip = tooltip;

    this.bindEvents();
    this.resize();
    window.addEventListener('resize', () => this.resize());
    requestAnimationFrame(() => this.renderLoop());
  }

  public setSampleRate(hz: number): void {
    if (this.sampleRate !== hz) {
      this.sampleRate = hz;
      this.allocateBuffers(hz);
      this.clear();
      this.setViewSpanSeconds(this.viewSpanSec);
    }
  }

  public getSampleRate(): number {
    return this.sampleRate;
  }

  public getCachedSeconds(): number {
    return (this.totalWritten - this.oldestIndex()) / this.sampleRate;
  }

  public setViewSpanSeconds(sec: number): void {
    this.blackbox = null;
    this.viewSpanSec = sec;
    const desired = Math.max(50, Math.min(this.maxSamples - BLOCK_SIZE, Math.round(sec * this.sampleRate)));
    if (this.followLive) {
      this.viewSpan = desired;
      this.viewStart = Math.max(this.oldestIndex(), this.totalWritten - this.viewSpan);
    } else {
      const center = this.viewStart + this.viewSpan * 0.5;
      this.viewSpan = desired;
      this.viewStart = Math.max(this.oldestIndex(), Math.round(center - desired * 0.5));
    }
    this.onSpanChanged?.(sec);
  }

  public getViewSpanSeconds(): number {
    return this.viewSpan / this.sampleRate;
  }

  public clear(): void {
    this.totalWritten = 0;
    this.viewStart = 0;
    this.smoothHead = 0;
    this.selStart = null;
    this.selEnd = null;
    this.markers = [];
    this.blackbox = null;
    this.setFollowLive(true);
    this.blkCnt.fill(0);
    this.lockedLinMax = 0;
    this.lowPeakSinceMs = 0;
  }

  public clearSelection(): void {
    this.selStart = null;
    this.selEnd = null;
  }

  public getTotalSamples(): number {
    return this.totalWritten;
  }

  public showBlackbox(entries: BlackboxEntry[] | null): void {
    this.blackbox = entries;
    this.setFollowLive(entries === null);
  }

  public isBlackboxView(): boolean {
    return this.blackbox !== null;
  }

  public pushBatch(samples: Float32Array, ranges: Uint8Array, vbusV: number, rate: number): void {
    if (this.paused) return;
    if (rate !== this.sampleRate) {
      this.setSampleRate(rate);
    }
    const cap = this.maxSamples;
    const bCap = this.maxBlocks;
    for (let i = 0; i < samples.length; i++) {
      const idx = this.totalWritten;
      const slot = idx % cap;
      const u = samples[i];
      this.currUa[slot] = u;
      this.voltV[slot] = vbusV;
      this.rngArr[slot] = ranges[i];

      // Update Level-1 aligned 64-sample lossless block
      const bSlot = (idx >> BLOCK_SHIFT) % bCap;
      if ((idx & (BLOCK_SIZE - 1)) === 0) {
        this.blkMin[bSlot] = u;
        this.blkMax[bSlot] = u;
        this.blkSum[bSlot] = u;
        this.blkVSum[bSlot] = vbusV;
        this.blkCnt[bSlot] = 1;
      } else {
        if (u < this.blkMin[bSlot]) this.blkMin[bSlot] = u;
        if (u > this.blkMax[bSlot]) this.blkMax[bSlot] = u;
        this.blkSum[bSlot] += u;
        this.blkVSum[bSlot] += vbusV;
        this.blkCnt[bSlot]++;
      }

      this.totalWritten++;
    }
  }

  public addMarker(timestampMs: number, label: string, kind: 'sys' | 'uart'): number {
    const idx = this.totalWritten;
    this.markers.push({ sampleIndex: idx, timestampMs, label, kind });
    if (this.markers.length > 500) this.markers.shift();
    return idx;
  }

  public jumpToSample(sampleIndex: number): void {
    this.blackbox = null;
    this.setFollowLive(false);
    this.viewStart = Math.max(this.oldestIndex(), sampleIndex - Math.floor(this.viewSpan / 2));
  }

  public fitLive(): void {
    this.blackbox = null;
    this.paused = false;
    this.setFollowLive(true);
    this.selStart = null;
    this.selEnd = null;
    const buf = this.sampleRate === 10000 ? 180 : 60;
    this.smoothHead = Math.max(0, this.totalWritten - buf);
    this.viewStart = Math.max(this.oldestIndex(), this.smoothHead - this.viewSpan);
  }

  public exportCsv(): string {
    const lines = ['time_s,current_uA,voltage_V,power_mW,range'];
    const start = this.selStart !== null && this.selEnd !== null
      ? Math.max(this.oldestIndex(), Math.min(this.selStart, this.selEnd))
      : Math.max(this.oldestIndex(), this.viewStart);
    const end = this.selStart !== null && this.selEnd !== null
      ? Math.min(this.totalWritten, Math.max(this.selStart, this.selEnd))
      : Math.min(this.totalWritten, this.viewStart + this.viewSpan);
    const dt = 1 / this.sampleRate;
    for (let i = start; i < end; i++) {
      const slot = i % this.maxSamples;
      const u = this.currUa[slot];
      const v = this.voltV[slot];
      const r = this.rngArr[slot];
      lines.push(`${((i - start) * dt).toFixed(6)},${u.toFixed(1)},${v.toFixed(3)},${((v * u) / 1000).toFixed(4)},${r}`);
    }
    return lines.join('\n');
  }

  private oldestIndex(): number {
    // Keep 1 block margin so pyramid blocks never partially wrap
    return Math.max(0, this.totalWritten - (this.maxSamples - BLOCK_SIZE));
  }

  public resize(): void {
    const rect = this.canvas.parentElement?.getBoundingClientRect();
    if (!rect) return;
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    this.canvas.width = Math.max(300, Math.floor(rect.width * dpr));
    this.canvas.height = Math.max(220, Math.floor(rect.height * dpr));
    this.ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  }

  private plotW(): number {
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    return this.canvas.width / dpr - PAD_L - PAD_R;
  }

  private plotH(): number {
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    return this.canvas.height / dpr - PAD_T - PAD_B;
  }

  private xToSample(x: number): number {
    const frac = Math.max(0, Math.min(1, (x - PAD_L) / Math.max(1, this.plotW())));
    return Math.round(this.viewStart + frac * this.viewSpan);
  }

  private bindEvents(): void {
    this.canvas.addEventListener('wheel', (e) => {
      if (this.blackbox) return;
      e.preventDefault();
      const rect = this.canvas.getBoundingClientRect();
      const mx = e.clientX - rect.left;
      const frac = Math.max(0, Math.min(1, (mx - PAD_L) / Math.max(1, this.plotW())));
      const anchor = this.viewStart + frac * this.viewSpan;
      const factor = e.deltaY > 0 ? 1.25 : 0.8;
      const newSpan = Math.max(50, Math.min(this.maxSamples - BLOCK_SIZE, Math.round(this.viewSpan * factor)));
      this.viewSpan = newSpan;
      if (this.followLive) {
        this.viewStart = Math.max(this.oldestIndex(), this.totalWritten - newSpan);
      } else {
        this.viewStart = Math.max(this.oldestIndex(), Math.round(anchor - frac * newSpan));
      }
      this.onSpanChanged?.(this.viewSpan / this.sampleRate);
    }, { passive: false });

    this.canvas.addEventListener('mousedown', (e) => {
      if (this.blackbox) return;
      const rect = this.canvas.getBoundingClientRect();
      const mx = e.clientX - rect.left;
      this.dragging = true;
      this.dragStartX = mx;
      this.dragStartViewStart = this.viewStart;
      if (e.button === 1 || e.altKey) {
        this.dragMode = 'pan';
      } else if (e.shiftKey) {
        this.dragMode = 'select';
      } else {
        this.dragMode = this.toolMode;
      }
      if (this.dragMode === 'select') {
        const s = this.xToSample(mx);
        this.selStart = s;
        this.selEnd = s;
      } else {
        this.setFollowLive(false);
      }
    });

    window.addEventListener('mousemove', (e) => {
      const rect = this.canvas.getBoundingClientRect();
      const mx = e.clientX - rect.left;
      const my = e.clientY - rect.top;
      if (mx >= PAD_L && mx <= PAD_L + this.plotW() && my >= PAD_T && my <= PAD_T + this.plotH()) {
        this.hoverX = mx;
      } else {
        this.hoverX = null;
        this.tooltip.classList.add('hidden');
      }

      if (!this.dragging || this.blackbox) return;
      if (this.dragMode === 'select') {
        this.selEnd = this.xToSample(mx);
      } else {
        const dx = mx - this.dragStartX;
        const ds = Math.round((dx / Math.max(1, this.plotW())) * this.viewSpan);
        const minStart = this.oldestIndex();
        const maxStart = Math.max(minStart, this.totalWritten - Math.floor(this.viewSpan * 0.1));
        this.viewStart = Math.max(minStart, Math.min(maxStart, this.dragStartViewStart - ds));
      }
    });

    window.addEventListener('mouseup', () => {
      if (this.dragging && this.dragMode === 'select' && this.selStart !== null && this.selEnd !== null) {
        if (Math.abs(this.selEnd - this.selStart) < 3) {
          this.selStart = null;
          this.selEnd = null;
        }
      }
      this.dragging = false;
    });

    this.canvas.addEventListener('dblclick', () => this.fitLive());
  }

  /* Lossless exact range query [a, b) using Level-1 64-sample blocks for O(1) speed! */
  private queryRangeExact(a: number, b: number): { min: number; max: number; sum: number; vsum: number; n: number } {
    let min = Infinity;
    let max = -Infinity;
    let sum = 0;
    let vsum = 0;
    let n = 0;

    const cap = this.maxSamples;
    const bCap = this.maxBlocks;
    let i = a;
    // Leading partial block
    while (i < b && (i & (BLOCK_SIZE - 1)) !== 0) {
      const slot = i % cap;
      const u = this.currUa[slot];
      if (u < min) min = u;
      if (u > max) max = u;
      sum += u;
      vsum += this.voltV[slot];
      n++;
      i++;
    }
    // Full aligned 64-sample blocks (zero sample skipping!)
    while (i + BLOCK_SIZE <= b) {
      const bSlot = (i >> BLOCK_SHIFT) % bCap;
      const mn = this.blkMin[bSlot];
      const mx = this.blkMax[bSlot];
      if (mn < min) min = mn;
      if (mx > max) max = mx;
      sum += this.blkSum[bSlot];
      vsum += this.blkVSum[bSlot];
      n += BLOCK_SIZE;
      i += BLOCK_SIZE;
    }
    // Trailing partial block
    while (i < b) {
      const slot = i % cap;
      const u = this.currUa[slot];
      if (u < min) min = u;
      if (u > max) max = u;
      sum += u;
      vsum += this.voltV[slot];
      n++;
      i++;
    }
    return { min, max, sum, vsum, n };
  }

  /* Estimate true quiet-valley baseline current (auto peak-rejected floor):
   * Splits [s, e) into short micro-windows (~20ms) so fast AC capacitor ripple averages out,
   * then computes the trimmed mean of the lower valley band (P5..P25), automatically rejecting
   * both high-power WiFi/BLE TX bursts and rare single-point negative undershoots.
   */
  private estimateBaselineUa(s: number, e: number, fallbackAvg: number): number {
    const count = e - s;
    if (count < 8) return fallbackAvg;

    const targetBinSamples = Math.max(4, Math.round(this.sampleRate * 0.02)); // ~20 ms
    let numBins = Math.floor(count / targetBinSamples);
    if (numBins > 400) numBins = 400;
    if (numBins < 12) numBins = Math.min(count, Math.max(4, Math.floor(count / 2)));

    const binLen = Math.max(1, Math.floor(count / numBins));
    const avgs = new Float64Array(numBins);
    for (let k = 0; k < numBins; k++) {
      const a = s + k * binLen;
      const b = k === numBins - 1 ? e : Math.min(e, a + binLen);
      const q = this.queryRangeExact(a, b);
      avgs[k] = q.n > 0 ? q.sum / q.n : fallbackAvg;
    }
    avgs.sort();

    // Trimmed lower-valley mean: skip bottom 5% outliers, average up to 25th percentile
    const lo = numBins >= 20 ? Math.floor(numBins * 0.05) : 0;
    const hi = Math.max(lo + 1, Math.floor(numBins * 0.25));
    let sum = 0;
    for (let k = lo; k < hi; k++) sum += avgs[k];
    const base = sum / (hi - lo);
    return Math.min(base, fallbackAvg);
  }

  private computeStats(startIdx: number, endIdx: number): WindowStats | null {
    const s = Math.max(this.oldestIndex(), startIdx);
    const e = Math.min(this.totalWritten, endIdx);
    if (e <= s) return null;
    const q = this.queryRangeExact(s, e);
    if (q.n <= 0) return null;

    const avgUa = q.sum / q.n;
    const baselineUa = this.estimateBaselineUa(s, e, avgUa);
    const avgV = q.vsum / q.n;
    const avgMw = (avgV * avgUa) / 1000;
    const dtSec = q.n / this.sampleRate;
    const chargeUah = avgUa * (dtSec / 3600);
    const energyUwh = avgMw * 1000 * (dtSec / 3600);
    const lastRange = this.rngArr[(e - 1) % this.maxSamples];
    return { count: q.n, minUa: q.min, baselineUa, avgUa, maxUa: q.max, avgV, avgMw, dtSec, chargeUah, energyUwh, lastRange };
  }

  private niceLinearMax(rawMax: number): number {
    const target = Math.max(20, rawMax * 1.15);
    const mag = Math.pow(10, Math.floor(Math.log10(target)));
    const norm = target / mag;
    if (norm <= 1.2) return 1.2 * mag;
    if (norm <= 1.5) return 1.5 * mag;
    if (norm <= 2) return 2 * mag;
    if (norm <= 2.5) return 2.5 * mag;
    if (norm <= 3) return 3 * mag;
    if (norm <= 4) return 4 * mag;
    if (norm <= 5) return 5 * mag;
    if (norm <= 6) return 6 * mag;
    if (norm <= 8) return 8 * mag;
    return 10 * mag;
  }

  private updateLinearCeiling(winMaxUa: number, nowMs: number): void {
    const needed = this.niceLinearMax(winMaxUa);
    if (this.lockedLinMax <= 0 || needed > this.lockedLinMax) {
      // Expand immediately when signal exceeds current ceiling
      this.lockedLinMax = needed;
      this.lowPeakSinceMs = 0;
    } else if (winMaxUa < this.lockedLinMax * 0.55) {
      // Only shrink after staying comfortably below 55% for 3.0 seconds (zero Y-axis bounce!)
      if (this.lowPeakSinceMs === 0) {
        this.lowPeakSinceMs = nowMs;
      } else if (nowMs - this.lowPeakSinceMs >= 3000) {
        this.lockedLinMax = needed;
        this.lowPeakSinceMs = 0;
      }
    } else {
      this.lowPeakSinceMs = 0;
    }
  }

  private mapY(ua: number, linMax: number, H: number): number {
    if (this.logScale) {
      const clamped = Math.max(LOG_MIN_UA, Math.min(LOG_MAX_UA, Math.abs(ua)));
      const norm = (Math.log10(clamped) - LOG_MIN) / (LOG_MAX - LOG_MIN);
      return PAD_T + H * (1 - norm);
    }
    const norm = Math.max(0, Math.min(1, ua / Math.max(10, linMax)));
    return PAD_T + H * (1 - norm);
  }

  private renderLoop(): void {
    this.draw();
    requestAnimationFrame(() => this.renderLoop());
  }

  private draw(): void {
    const ctx = this.ctx;
    const dpr = Math.min(window.devicePixelRatio || 1, 2);
    const W_full = this.canvas.width / dpr;
    const H_full = this.canvas.height / dpr;
    const W = W_full - PAD_L - PAD_R;
    const H = H_full - PAD_T - PAD_B;

    const p = this.pal;
    ctx.fillStyle = p.bg;
    ctx.fillRect(0, 0, W_full, H_full);

    if (this.blackbox) {
      this.drawBlackbox(ctx, W, H);
      return;
    }

    const nowPerf = performance.now();
    const dtSec = this.lastFramePerfMs > 0 ? Math.min(0.05, (nowPerf - this.lastFramePerfMs) / 1000) : 0.016;
    this.lastFramePerfMs = nowPerf;

    /* Smooth continuous playhead (PLL-locked ~60ms behind packet burst edge)
     * Eliminates 20Hz USB packet stepping so scrolling runs at native 60/120/144 FPS!
     */
    if (this.followLive && !this.paused && this.totalWritten > 0) {
      const jitterBuf = this.sampleRate === 10000 ? 180 : 60; // 18ms @ 10k, 60ms @ 1k
      const targetHead = Math.max(0, this.totalWritten - jitterBuf);
      const err = targetHead - this.smoothHead;
      if (Math.abs(err) > this.sampleRate * 0.35 || this.smoothHead === 0) {
        this.smoothHead = targetHead;
      } else {
        this.smoothHead += dtSec * this.sampleRate + err * Math.min(1, dtSec * 3.5);
        if (this.smoothHead > this.totalWritten) this.smoothHead = this.totalWritten;
        if (this.smoothHead < this.oldestIndex()) this.smoothHead = this.oldestIndex();
      }
      this.viewStart = Math.max(this.oldestIndex(), this.smoothHead - this.viewSpan);
    }

    const start = Math.max(this.oldestIndex(), Math.floor(this.viewStart));
    const maxVisible = this.followLive ? Math.ceil(this.smoothHead) : Math.ceil(this.viewStart + this.viewSpan);
    const end = Math.min(this.totalWritten, Math.ceil(this.viewStart + this.viewSpan), maxVisible);

    // Emit summary card stats calmly at 5 Hz (200 ms)
    if (nowPerf - this.lastStatsEmitMs >= 200 || this.dragging) {
      this.lastStatsEmitMs = nowPerf;
      const winStats = this.computeStats(start, end);
      const selStats =
        this.selStart !== null && this.selEnd !== null
          ? this.computeStats(Math.min(this.selStart, this.selEnd), Math.max(this.selStart, this.selEnd))
          : null;
      this.onWindowStats?.(winStats, selStats);
      if (winStats) {
        this.updateLinearCeiling(winStats.maxUa, nowPerf);
      }
    }

    const linMax = this.lockedLinMax > 0 ? this.lockedLinMax : 500_000;

    // Soft Y Grid
    ctx.strokeStyle = p.grid;
    ctx.lineWidth = 1;
    ctx.fillStyle = p.axis;
    ctx.font = '11px ui-monospace, SFMono-Regular, Menlo, monospace';
    ctx.textAlign = 'right';
    ctx.textBaseline = 'middle';

    if (this.logScale) {
      for (const tick of LOG_TICKS) {
        const y = this.mapY(tick, linMax, H);
        ctx.beginPath();
        ctx.moveTo(PAD_L, y);
        ctx.lineTo(PAD_L + W, y);
        ctx.stroke();
        ctx.fillText(fmtCurrent(tick).replace(/\.0+\s/, ' '), PAD_L - 8, y);
      }
    } else {
      for (let i = 0; i <= 5; i++) {
        const val = (linMax * i) / 5;
        const y = PAD_T + H * (1 - i / 5);
        ctx.beginPath();
        ctx.moveTo(PAD_L, y);
        ctx.lineTo(PAD_L + W, y);
        ctx.stroke();
        ctx.fillText(fmtCurrent(val), PAD_L - 8, y);
      }
    }

    // Soft X Grid (positive elapsed time from capture start: 0s -> ...)
    ctx.textAlign = 'center';
    ctx.textBaseline = 'top';
    const xTicks = 8;
    const spanSec = this.viewSpan / this.sampleRate;
    for (let i = 0; i <= xTicks; i++) {
      const x = PAD_L + (W * i) / xTicks;
      ctx.beginPath();
      ctx.moveTo(x, PAD_T);
      ctx.lineTo(x, PAD_T + H);
      ctx.stroke();
      const sIdx = this.viewStart + (this.viewSpan * i) / xTicks;
      const elapsedSec = sIdx / this.sampleRate;
      ctx.fillText(fmtElapsedTick(elapsedSec, spanSec), x, PAD_T + H + 8);
    }

    // Selection overlay
    if (this.selStart !== null && this.selEnd !== null) {
      const s0 = Math.min(this.selStart, this.selEnd);
      const s1 = Math.max(this.selStart, this.selEnd);
      const x0 = PAD_L + ((s0 - this.viewStart) / this.viewSpan) * W;
      const x1 = PAD_L + ((s1 - this.viewStart) / this.viewSpan) * W;
      const cl0 = Math.max(PAD_L, x0);
      const cl1 = Math.min(PAD_L + W, x1);
      if (cl1 > cl0) {
        ctx.fillStyle = p.selFill;
        ctx.fillRect(cl0, PAD_T, cl1 - cl0, H);
        ctx.strokeStyle = p.selEdge;
        ctx.beginPath();
        ctx.moveTo(cl0, PAD_T); ctx.lineTo(cl0, PAD_T + H);
        ctx.moveTo(cl1, PAD_T); ctx.lineTo(cl1, PAD_T + H);
        ctx.stroke();
      }
    }

    /* WORLD-SPACE FIXED POWER-OF-2 BUCKET RENDERING (ZERO SCROLLING FLICKER!)
     * Every bucket covers fixed global sample range [k*B .. (k+1)*B).
     * As the waveform scrolls right-to-left, each spike's exact min/max/avg stays
     * 100% constant — never dancing up and down!
     */
    if (end > start && W > 4) {
      const rawSamplesPerPx = this.viewSpan / W;
      let bucketSize = 1;
      while (bucketSize * 2 <= rawSamplesPerPx * 1.4) {
        bucketSize *= 2;
      }

      const firstBucket = Math.floor(start / bucketSize);
      const lastBucket = Math.floor((end - 1) / bucketSize);

      const ptsX: number[] = [];
      const ptsYMin: number[] = [];
      const ptsYMax: number[] = [];
      const ptsYAvg: number[] = [];

      ctx.save();
      ctx.beginPath();
      ctx.rect(PAD_L, PAD_T, W, H);
      ctx.clip();

      for (let b = firstBucket; b <= lastBucket; b++) {
        const a = Math.max(start, b * bucketSize);
        const c = Math.min(end, (b + 1) * bucketSize);
        if (c <= a) continue;

        const q = this.queryRangeExact(a, c);
        if (q.n <= 0) continue;

        const centerSample = b * bucketSize + bucketSize * 0.5;
        const x = PAD_L + ((centerSample - this.viewStart) / this.viewSpan) * W;
        ptsX.push(x);
        ptsYMin.push(this.mapY(q.max, linMax, H)); // top pixel (peak current)
        ptsYMax.push(this.mapY(q.min, linMax, H)); // bottom pixel (valley current)
        ptsYAvg.push(this.mapY(q.sum / q.n, linMax, H));
      }

      if (ptsX.length > 0) {
        if (bucketSize > 1) {
          // 1. Calm Min-Max envelope band
          ctx.fillStyle = p.envFill;
          ctx.beginPath();
          ctx.moveTo(ptsX[0], ptsYMin[0]);
          for (let i = 1; i < ptsX.length; i++) ctx.lineTo(ptsX[i], ptsYMin[i]);
          for (let i = ptsX.length - 1; i >= 0; i--) ctx.lineTo(ptsX[i], ptsYMax[i]);
          ctx.closePath();
          ctx.fill();

          // 2. Soft peak contour (top envelope) so Wi-Fi/BLE bursts look solid & steady
          ctx.strokeStyle = p.envStroke;
          ctx.lineWidth = 1;
          ctx.beginPath();
          ctx.moveTo(ptsX[0], ptsYMin[0]);
          for (let i = 1; i < ptsX.length; i++) ctx.lineTo(ptsX[i], ptsYMin[i]);
          ctx.stroke();
        }

        // 3. Steady, eye-friendly average trace
        ctx.strokeStyle = p.avgLine;
        ctx.lineWidth = 1.6;
        ctx.beginPath();
        ctx.moveTo(ptsX[0], ptsYAvg[0]);
        for (let i = 1; i < ptsX.length; i++) ctx.lineTo(ptsX[i], ptsYAvg[i]);
        ctx.stroke();
      }
      ctx.restore();

      // Subtle industry-standard legend when zoomed out into Avg + Min/Max envelope mode
      if (bucketSize > 1 && W > 260) {
        const lx = PAD_L + W - 156;
        const ly = PAD_T + 8;
        ctx.save();
        ctx.fillStyle = p.bg;
        ctx.globalAlpha = 0.82;
        ctx.fillRect(lx - 6, ly - 3, 154, 20);
        ctx.globalAlpha = 1;
        ctx.strokeStyle = p.grid;
        ctx.lineWidth = 1;
        ctx.strokeRect(lx - 6, ly - 3, 154, 20);

        // Swatch 1: Average line
        ctx.strokeStyle = p.avgLine;
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.moveTo(lx, ly + 7);
        ctx.lineTo(lx + 14, ly + 7);
        ctx.stroke();

        ctx.fillStyle = p.axis;
        ctx.font = '11px -apple-system, BlinkMacSystemFont, "PingFang SC", sans-serif';
        ctx.textAlign = 'left';
        ctx.textBaseline = 'middle';
        ctx.fillText('区间均值', lx + 18, ly + 7);

        // Swatch 2: Peak-valley envelope
        const sx = lx + 74;
        ctx.fillStyle = p.envFill;
        ctx.fillRect(sx, ly + 3, 14, 8);
        ctx.strokeStyle = p.envStroke;
        ctx.lineWidth = 1;
        ctx.beginPath();
        ctx.moveTo(sx, ly + 3);
        ctx.lineTo(sx + 14, ly + 3);
        ctx.stroke();
        ctx.fillStyle = p.axis;
        ctx.fillText('峰谷包络', sx + 18, ly + 7);
        ctx.restore();
      }
    }

    // Subtle event markers
    for (const m of this.markers) {
      if (m.sampleIndex < this.viewStart || m.sampleIndex > this.viewStart + this.viewSpan) continue;
      const x = PAD_L + ((m.sampleIndex - this.viewStart) / this.viewSpan) * W;
      ctx.strokeStyle = m.kind === 'uart' ? p.markerUart : p.markerSys;
      ctx.setLineDash([3, 4]);
      ctx.beginPath();
      ctx.moveTo(x, PAD_T);
      ctx.lineTo(x, PAD_T + H);
      ctx.stroke();
      ctx.setLineDash([]);
    }

    // Hover crosshair, point dot & clean single-point tooltip
    if (this.hoverX !== null && end > start) {
      const idx = this.xToSample(this.hoverX);
      if (idx >= start && idx < end) {
        const rawSamplesPerPx = this.viewSpan / Math.max(1, W);
        let u: number;
        let v: number;
        if (rawSamplesPerPx <= 1.5) {
          const slot = idx % this.maxSamples;
          u = this.currUa[slot];
          v = this.voltV[slot];
        } else {
          const halfWin = Math.max(1, Math.floor(rawSamplesPerPx * 0.5));
          const a = Math.max(start, idx - halfWin);
          const b = Math.min(end, idx + halfWin + 1);
          const q = this.queryRangeExact(a, b);
          u = q.sum / q.n;
          v = q.vsum / q.n;
        }

        ctx.strokeStyle = p.crosshair;
        ctx.beginPath();
        ctx.moveTo(this.hoverX, PAD_T);
        ctx.lineTo(this.hoverX, PAD_T + H);
        ctx.stroke();

        // Highlight the exact point on the trace
        const py = this.mapY(u, linMax, H);
        ctx.fillStyle = p.avgLine;
        ctx.beginPath();
        ctx.arc(this.hoverX, py, 3.2, 0, Math.PI * 2);
        ctx.fill();

        const elapsedSec = idx / this.sampleRate;
        this.tooltip.classList.remove('hidden');
        this.tooltip.style.left = `${Math.min(W_full - 170, this.hoverX + 12)}px`;
        this.tooltip.style.top = `${PAD_T + 8}px`;
        this.tooltip.innerHTML =
          `<b>${fmtCurrent(u)}</b> · ${v.toFixed(2)} V<br>` +
          `${fmtPowerMw((v * u) / 1000)} · ${fmtElapsedExact(elapsedSec)}`;
      } else {
        this.tooltip.classList.add('hidden');
      }
    }
  }

  private drawBlackbox(ctx: CanvasRenderingContext2D, W: number, H: number): void {
    const p = this.pal;
    const bb = this.blackbox!;
    const linMax = this.niceLinearMax(bb.reduce((m, e) => Math.max(m, e.maxUa), 100));

    ctx.strokeStyle = p.grid;
    ctx.fillStyle = p.axis;
    ctx.font = '11px ui-monospace, SFMono-Regular, Menlo, monospace';
    ctx.textAlign = 'right';
    ctx.textBaseline = 'middle';

    for (let i = 0; i <= 5; i++) {
      const y = PAD_T + H * (1 - i / 5);
      ctx.beginPath();
      ctx.moveTo(PAD_L, y);
      ctx.lineTo(PAD_L + W, y);
      ctx.stroke();
      ctx.fillText(fmtCurrent((linMax * i) / 5), PAD_L - 8, y);
    }

    if (bb.length === 0) {
      ctx.fillStyle = p.axis;
      ctx.textAlign = 'center';
      ctx.fillText('片内黑匣子暂无记录（每秒自动写入 1 条）', PAD_L + W / 2, PAD_T + H / 2);
      return;
    }

    ctx.fillStyle = p.envFill;
    ctx.beginPath();
    bb.forEach((e, i) => {
      const x = PAD_L + (i / Math.max(1, bb.length - 1)) * W;
      const y = this.mapY(e.maxUa, linMax, H);
      if (i === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    });
    for (let i = bb.length - 1; i >= 0; i--) {
      const x = PAD_L + (i / Math.max(1, bb.length - 1)) * W;
      ctx.lineTo(x, this.mapY(bb[i].minUa, linMax, H));
    }
    ctx.closePath();
    ctx.fill();

    ctx.strokeStyle = p.avgLine;
    ctx.lineWidth = 1.8;
    ctx.beginPath();
    bb.forEach((e, i) => {
      const x = PAD_L + (i / Math.max(1, bb.length - 1)) * W;
      const y = this.mapY(e.avgUa, linMax, H);
      if (i === 0) ctx.moveTo(x, y);
      else ctx.lineTo(x, y);
    });
    ctx.stroke();

    ctx.fillStyle = p.axis;
    ctx.textAlign = 'center';
    ctx.textBaseline = 'top';
    for (let i = 0; i <= 5; i++) {
      const idx = Math.floor(((bb.length - 1) * i) / 5);
      const x = PAD_L + (i / 5) * W;
      ctx.fillText(fmtTimeOffset(-bb[idx].secAgo), x, PAD_T + H + 8);
    }
  }
}
