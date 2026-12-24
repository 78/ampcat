import './style.css';
import {
  DeviceInfo,
  fmtChargeUah,
  fmtCurrent,
  fmtPowerMw,
  StreamPacket,
} from './protocol';
import {
  fetchFirmwareBinary,
  fetchFirmwareManifest,
  FirmwareManifest,
  flashFirmwareToBootloader,
  NeedsBootloaderPickerError,
  OtaProgress,
  pickBootloaderDevice,
  waitForBootloaderDevice,
} from './ota';
import { WaveformScope, WindowStats } from './scope';
import { AmpCatWebUSB, USBDevice } from './webusb';

const $ = <T extends HTMLElement>(id: string) => document.getElementById(id) as T;

const usb = new AmpCatWebUSB();
const scope = new WaveformScope($<HTMLCanvasElement>('scope-canvas'), $('scope-tooltip'));

let streamRateMode: 1 | 2 = 1; // 1 kSPS default (holds 10 min in browser RAM)
let capturing = false;
let lastSeq: number | null = null;
let droppedPkts = 0;
let lastInfo: DeviceInfo | null = null;
let latestManifest: FirmwareManifest | null = null;
let otaBusy = false;
let pendingOtaBin: Uint8Array | null = null;

/* ---------------- Theme Management (auto / light / dark, follows OS by default) ---------------- */
type ThemePref = 'auto' | 'light' | 'dark';
const osDarkQuery = window.matchMedia('(prefers-color-scheme: dark)');
const THEME_TITLES: Record<ThemePref, string> = {
  auto: '外观主题：跟随系统',
  light: '外观主题：浅色',
  dark: '外观主题：深色',
};

function closeThemeMenu(): void {
  $('theme-menu').classList.add('hidden');
  $('btn-theme').classList.remove('btn-active');
}

function closeDeviceMenu(): void {
  $('device-menu').classList.add('hidden');
  $('btn-device').classList.remove('btn-active');
}

function closePopovers(): void {
  closeThemeMenu();
  closeDeviceMenu();
}

function applyTheme(pref: ThemePref): void {
  localStorage.setItem('ampcat-theme', pref);
  const root = document.documentElement;
  if (pref === 'auto') {
    root.removeAttribute('data-theme');
  } else {
    root.setAttribute('data-theme', pref);
  }
  const effectiveDark = pref === 'dark' || (pref === 'auto' && osDarkQuery.matches);
  scope.setDarkTheme(effectiveDark);

  $('icon-theme-auto').classList.toggle('hidden', pref !== 'auto');
  $('icon-theme-light').classList.toggle('hidden', pref !== 'light');
  $('icon-theme-dark').classList.toggle('hidden', pref !== 'dark');
  $('btn-theme').title = THEME_TITLES[pref];

  document.querySelectorAll<HTMLButtonElement>('.theme-opt').forEach((b) => {
    b.classList.toggle('active', b.dataset.theme === pref);
  });
}

$('btn-theme').addEventListener('click', (e) => {
  e.stopPropagation();
  closeDeviceMenu();
  const open = $('theme-menu').classList.toggle('hidden') === false;
  $('btn-theme').classList.toggle('btn-active', open);
});

$('btn-device').addEventListener('click', (e) => {
  e.stopPropagation();
  closeThemeMenu();
  const open = $('device-menu').classList.toggle('hidden') === false;
  $('btn-device').classList.toggle('btn-active', open);
});

document.querySelectorAll<HTMLButtonElement>('.theme-opt').forEach((btn) => {
  btn.addEventListener('click', (e) => {
    e.stopPropagation();
    const pref = (btn.dataset.theme as ThemePref) ?? 'auto';
    applyTheme(pref);
    closeThemeMenu();
  });
});

osDarkQuery.addEventListener('change', () => {
  const saved = (localStorage.getItem('ampcat-theme') as ThemePref | null) ?? 'auto';
  if (saved === 'auto') applyTheme('auto');
});

applyTheme((localStorage.getItem('ampcat-theme') as ThemePref | null) ?? 'auto');

/* ---------------- Unified Settings Modal & Tabs ---------------- */
function closeModals(): void {
  if (otaBusy) return;
  $('modal-backdrop').classList.add('hidden');
  $('dlg-settings').classList.add('hidden');
}

function selectSettingsTab(tabId: 'tab-general' | 'tab-uart' | 'tab-ota'): void {
  document.querySelectorAll<HTMLButtonElement>('.modal-tab').forEach((t) => {
    t.classList.toggle('active', t.dataset.tab === tabId);
  });
  document.querySelectorAll('.tab-pane').forEach((p) => {
    p.classList.toggle('hidden', p.id !== tabId);
  });
  if (tabId === 'tab-ota' && !otaBusy) {
    void fetchFirmwareManifest().then((m) => {
      if (m) {
        latestManifest = m;
        updateOtaUi();
      }
    });
  }
}

function openSettings(tabId: 'tab-general' | 'tab-uart' | 'tab-ota' = 'tab-general'): void {
  closePopovers();
  selectSettingsTab(tabId);
  $('dlg-settings').classList.remove('hidden');
  $('modal-backdrop').classList.remove('hidden');
}

$('btn-settings').addEventListener('click', () => openSettings('tab-general'));
$('btn-welcome-ota').addEventListener('click', () => openSettings('tab-ota'));

document.querySelectorAll<HTMLButtonElement>('.modal-tab').forEach((tab) => {
  tab.addEventListener('click', () => {
    const id = tab.dataset.tab as 'tab-general' | 'tab-uart' | 'tab-ota' | undefined;
    if (id) selectSettingsTab(id);
  });
});

document.addEventListener('click', (e) => {
  const target = e.target as Node;
  const themeWrap = document.querySelector('.theme-wrap');
  if (themeWrap && !themeWrap.contains(target)) closeThemeMenu();
  const devWrap = document.querySelector('.device-wrap');
  if (devWrap && !devWrap.contains(target)) closeDeviceMenu();
});

document.querySelectorAll('.modal-close').forEach((btn) => {
  btn.addEventListener('click', closeModals);
});

$('modal-backdrop').addEventListener('click', (e) => {
  if (e.target === $('modal-backdrop')) closeModals();
});

/* ---------------- Logs & Status Badges ---------------- */
function appendLog(tsMs: number, kind: 'sys' | 'uart', text: string, sampleIdx?: number): void {
  const logEl = $('event-log');
  const row = document.createElement('div');
  row.className = 'log-line';
  const sec = (tsMs / 1000).toFixed(3);
  row.innerHTML = `<span class="log-ts">${sec}s</span><span class="${kind === 'uart' ? 'log-uart' : 'log-sys'}">${text.replace(/</g, '&lt;')}</span>`;
  if (sampleIdx !== undefined) {
    row.title = '点击跳转到该时刻波形';
    row.addEventListener('click', () => {
      closeModals();
      scope.jumpToSample(sampleIdx);
    });
  }
  logEl.appendChild(row);
  while (logEl.children.length > 300) logEl.removeChild(logEl.firstChild!);
  logEl.scrollTop = logEl.scrollHeight;
}

function updateAttachBadge(state: number): void {
  const el = $('attach-badge');
  el.className = 'pill-badge';
  if (state === 0) {
    el.classList.add('badge-muted');
    el.textContent = '空载';
  } else if (state === 1) {
    el.classList.add('badge-ok');
    el.textContent = 'USB-C 已接入';
  } else if (state === 2) {
    el.classList.add('badge-warn');
    el.textContent = '猫尾线 (请选压)';
  } else {
    el.classList.add('badge-danger');
    el.textContent = '线缆异常锁死';
  }
  /* Show 3.3V / 3.7V whenever NOT a standard 5V USB-C device (works for Cat-Tail & plain DIY VBUS/GND cables) */
  const showLowV = state === 0 || state === 2;
  document.querySelectorAll<HTMLButtonElement>('.cattail-only').forEach((b) => {
    b.classList.toggle('hidden', !showLowV);
  });
}

function highlightSpanButton(sec: number): void {
  document.querySelectorAll<HTMLButtonElement>('.span-btn').forEach((b) => {
    const bSec = Number(b.dataset.sec);
    b.classList.toggle('active', Math.abs(bSec - sec) < Math.max(0.2, sec * 0.05));
  });
}

function fmtDuration(sec: number, isSel: boolean): string {
  if (sec < 1) {
    const ms = sec * 1000;
    return ms < 10 ? `${ms.toFixed(1)} ms` : `${Math.round(ms)} ms`;
  }
  if (sec < 60) {
    return isSel ? `${sec.toFixed(sec < 10 ? 3 : 2)} s` : `${sec.toFixed(1)} s`;
  }
  const m = Math.floor(sec / 60);
  const s = sec - m * 60;
  if (isSel) return `${m}m ${s.toFixed(1).padStart(4, '0')}s`;
  return `${m}m ${Math.round(s).toString().padStart(2, '0')}s`;
}

function syncUiFromInfo(info: DeviceInfo): void {
  lastInfo = info;
  const devName = usb.getDeviceName();
  $('device-name-label').textContent = devName;
  $('device-menu-title').textContent = devName;
  $('device-menu-sub').textContent = `v${info.fwVersion} · ${info.usbHs ? '480 Mbps' : '12 Mbps'}`;
  updateAttachBadge(info.attachState);

  document.querySelectorAll<HTMLButtonElement>('.pwr-btn').forEach((b) => {
    b.classList.toggle('active', Number(b.dataset.vout) === info.voutMode);
  });
  document.querySelectorAll<HTMLButtonElement>('.mux-btn').forEach((b) => {
    b.classList.toggle('active', Number(b.dataset.mux) === info.muxMode);
  });
  $<HTMLInputElement>('chk-auto5v').checked = info.autoPolicy;
  $<HTMLSelectElement>('sel-ocp').value = info.ocpEnabled ? String(info.ocpLimitMa) : '0';
  $('ocp-flag').classList.toggle('hidden', !info.ocpTripped);
  $<HTMLSelectElement>('sel-range').value = String(info.rangeLock);
  $<HTMLInputElement>('rng-led').value = String(info.ledBrightness);
  $('lbl-led-val').textContent = `${info.ledBrightness}%`;
  updateOtaUi();
}

function setCaptureUi(running: boolean): void {
  capturing = running;
  const btn = $<HTMLButtonElement>('btn-capture');
  btn.textContent = running ? '■ 停止' : '▶ 启动';
  btn.classList.toggle('btn-capture-stop', running);
  btn.classList.toggle('btn-capture-start', !running);
  btn.title = running ? '停止采集后可切换 1k / 10k 采样率' : '按所选采样率开始新一轮采集';

  $<HTMLButtonElement>('btn-rate-1k').disabled = running;
  $<HTMLButtonElement>('btn-rate-10k').disabled = running;
  $('rate-group').title = running
    ? '采集中不可切换采样率，请先点击「停止」'
    : '选择采样率后点击「启动」（均完整缓存 10 分钟）';

  const chkLive = $<HTMLInputElement>('chk-live');
  chkLive.disabled = !running;
  if (!running) {
    scope.setFollowLive(false);
  }
}

function setConnectedState(connected: boolean): void {
  closePopovers();
  $('welcome-view').classList.toggle('hidden', connected);
  $('workspace-view').classList.toggle('hidden', !connected);
  document.querySelectorAll('.conn-only').forEach((el) => {
    el.classList.toggle('hidden', !connected);
  });

  for (const id of ['btn-cal-zero', 'uart-tx-input', 'btn-uart-send']) {
    $<HTMLButtonElement>(id).disabled = !connected;
  }
  $<HTMLButtonElement>('btn-csv').disabled = !connected && scope.getTotalSamples() === 0;

  if (connected) {
    const devName = usb.getDeviceName();
    $('device-name-label').textContent = devName;
    $('device-menu-title').textContent = devName;
    requestAnimationFrame(() => scope.resize());
  } else {
    lastInfo = null;
    setCaptureUi(false);
    $('ocp-flag').classList.add('hidden');
    updateAttachBadge(0);
    updateOtaUi();
  }
}

async function startCapture(): Promise<void> {
  if (!usb.isConnected()) return;
  lastSeq = null;
  droppedPkts = 0;
  scope.setSampleRate(streamRateMode === 2 ? 10000 : 1000);
  scope.clear();
  scope.fitLive();
  setCaptureUi(true);
  await usb.setStream(streamRateMode);
}

async function stopCapture(): Promise<void> {
  setCaptureUi(false);
  if (!usb.isConnected()) return;
  try {
    await usb.setStream(0);
  } catch {
    // ignore
  }
}

const connectButton = $<HTMLButtonElement>('btn-connect');
const connectError = $('connect-error');

function showConnectionError(err: unknown): void {
  const message = err instanceof Error ? err.message : String(err);
  const detail = err instanceof Error && err.cause ? err.cause : err;
  appendLog(0, 'sys', `[USB] ${detail}`);
  connectError.textContent = err instanceof DOMException
    ? '无法访问 USB 设备，请检查浏览器的 USB 权限后重试。'
    : message || '连接失败，请重新插入 AmpCat 后重试。';
}

async function onConnected(): Promise<void> {
  try {
    const info = await usb.getInfo();
    syncUiFromInfo(info);
    await startCapture();
    connectError.textContent = '';
    setConnectedState(true);
    appendLog(info.uptimeMs, 'sys', `[USB] 已连接 ${usb.getDeviceName()} v${info.fwVersion} (${info.usbHs ? '480M HS' : '12M FS'})`);
  } catch (cause) {
    await usb.disconnect();
    usb.setAutoReconnect(true);
    setConnectedState(false);
    throw new Error('已打开 AmpCat，但无法开始采集。请重新插入设备后重试。', { cause });
  }
}

// The picker, page load and USB plug-in event can overlap. Only one may claim
// the interface at a time. OTA manages its own reconnect loop while flashing.
async function connectMonitor(source: 'picker' | 'startup' | USBDevice): Promise<void> {
  if (connectButton.disabled || usb.isConnected() || otaBusy) return;
  connectButton.disabled = true;
  connectButton.textContent = '正在连接…';
  connectError.textContent = '';
  try {
    const opened = source === 'picker'
      ? await usb.connect()
      : await usb.tryAutoReconnect(source === 'startup' ? undefined : source);
    if (opened) await onConnected();
  } catch (err) {
    showConnectionError(err);
  } finally {
    connectButton.disabled = false;
    connectButton.textContent = connectError.textContent ? '重新连接' : '连接设备';
  }
}

usb.onDisconnect = () => {
  setConnectedState(false);
  appendLog(0, 'sys', '[USB] 设备已断开');
};
usb.onDeviceAvailable = (dev) => void connectMonitor(dev);

usb.onStream = (pkt: StreamPacket) => {
  if (!capturing) return;
  if (lastSeq !== null) {
    const diff = (pkt.seq - lastSeq) & 0xffff;
    if (diff > 1 && diff < 32768) droppedPkts += diff - 1;
  }
  lastSeq = pkt.seq;

  scope.pushBatch(pkt.samplesUa, pkt.ranges, pkt.vbusV, pkt.sampleRate);

  updateAttachBadge(pkt.attachState);
  $('ocp-flag').classList.toggle('hidden', !pkt.ocpTripped);
  document.querySelectorAll<HTMLButtonElement>('.pwr-btn').forEach((b) => {
    b.classList.toggle('active', Number(b.dataset.vout) === pkt.voutMode);
  });
  document.querySelectorAll<HTMLButtonElement>('.mux-btn').forEach((b) => {
    b.classList.toggle('active', Number(b.dataset.mux) === pkt.muxMode);
  });
};

usb.onEvent = (ev) => {
  const kind = ev.eventType === 0 ? 'uart' : 'sys';
  const idx = scope.addMarker(ev.timestampMs, ev.text.trim(), kind);
  appendLog(ev.timestampMs, kind, ev.text.trim(), idx);
};

/* Calm ~5 Hz summary card update */
scope.onWindowStats = (win: WindowStats | null, sel: WindowStats | null) => {
  const active = sel ?? win;
  const isSel = sel !== null;

  $('lbl-avg-title').textContent = isSel ? '框选平均电流' : '平均电流';
  $('lbl-energy-title').textContent = isSel ? '框选累计电量' : '累计电量';
  $('lbl-dt-title').textContent = isSel ? '框选时长' : '视野时长';
  $('lbl-sel-esc').classList.toggle('hidden', !isSel);

  if (!active) {
    $('val-avg').textContent = '--';
    $('val-minmax').textContent = '-- / --';
    $('val-power').textContent = '--';
    $('lbl-vbus').textContent = '-- V';
    $('val-charge').textContent = '--';
    $('val-dt').textContent = '--';
    return;
  }

  $('val-avg').textContent = fmtCurrent(active.avgUa);
  $('val-minmax').textContent = `${fmtCurrent(active.maxUa)} / ${fmtCurrent(active.baselineUa)}`;
  $('range-pill').textContent = active.lastRange === 0 ? 'µA 档' : active.lastRange === 1 ? 'mA 档' : 'A 档';
  $('val-power').textContent = fmtPowerMw(active.avgMw);
  $('lbl-vbus').textContent = `${active.avgV.toFixed(2)} V`;
  $('val-charge').textContent = fmtChargeUah(active.chargeUah);
  $('val-dt').textContent = fmtDuration(active.dtSec, isSel);

  const totalSec = scope.getCachedSeconds().toFixed(0);
  $('scope-stats').textContent = `已缓存 ${totalSec}s · ${droppedPkts > 0 ? `丢包 ${droppedPkts} · ` : ''}1–7切视野 · Shift框选`;
  $<HTMLButtonElement>('btn-csv').disabled = scope.getTotalSamples() === 0;
};

scope.onSpanChanged = (sec) => highlightSpanButton(sec);

function syncLiveSwitch(isLive: boolean): void {
  $<HTMLInputElement>('chk-live').checked = isLive;
}
scope.onFollowLiveChanged = (live) => syncLiveSwitch(live);

$('chk-live').addEventListener('change', () => {
  const wantLive = $<HTMLInputElement>('chk-live').checked;
  if (wantLive) {
    scope.fitLive();
    highlightSpanButton(scope.getViewSpanSeconds());
  } else {
    scope.setFollowLive(false);
  }
});

/* ---------------- Main Controls ---------------- */
connectButton.addEventListener('click', () => void connectMonitor('picker'));

$('btn-disconnect').addEventListener('click', async () => {
  closeDeviceMenu();
  if (!usb.isConnected()) return;
  await stopCapture();
  await usb.disconnect();
  setConnectedState(false);
});

$('btn-capture').addEventListener('click', () => {
  if (!usb.isConnected()) return;
  if (capturing) {
    void stopCapture();
  } else {
    void startCapture();
  }
});

function toggleFreezeView(): void {
  if (scope.followLive) {
    scope.setFollowLive(false);
  } else {
    scope.fitLive();
    highlightSpanButton(scope.getViewSpanSeconds());
  }
}

function selectSpanSec(sec: number): void {
  scope.setViewSpanSeconds(sec);
}

document.querySelectorAll<HTMLButtonElement>('.span-btn').forEach((btn) => {
  btn.addEventListener('click', () => selectSpanSec(Number(btn.dataset.sec)));
});

function setLogScale(isLog: boolean): void {
  scope.logScale = isLog;
  $('btn-scale-log').classList.toggle('active', isLog);
  $('btn-scale-lin').classList.toggle('active', !isLog);
}
$('btn-scale-lin').addEventListener('click', () => setLogScale(false));
$('btn-scale-log').addEventListener('click', () => setLogScale(true));

$('btn-tool-pan').addEventListener('click', () => {
  scope.toolMode = 'pan';
  $('btn-tool-pan').classList.add('active');
  $('btn-tool-sel').classList.remove('active');
  $('scope-canvas').style.cursor = 'grab';
});
$('btn-tool-sel').addEventListener('click', () => {
  scope.toolMode = 'select';
  $('btn-tool-sel').classList.add('active');
  $('btn-tool-pan').classList.remove('active');
  $('scope-canvas').style.cursor = 'crosshair';
});

/* Keyboard Shortcuts */
const SPAN_KEYS: Record<string, number> = {
  '1': 1, '2': 3, '3': 10, '4': 30, '5': 60, '6': 300, '7': 600,
};
window.addEventListener('keydown', (e) => {
  if (e.key === 'Escape') {
    if (!$('modal-backdrop').classList.contains('hidden')) {
      closeModals();
      return;
    }
    if (!$('theme-menu').classList.contains('hidden') || !$('device-menu').classList.contains('hidden')) {
      closePopovers();
      return;
    }
    scope.clearSelection();
    return;
  }
  const tag = (e.target as HTMLElement)?.tagName;
  if (tag === 'INPUT' || tag === 'SELECT' || tag === 'TEXTAREA') return;
  if (!$('modal-backdrop').classList.contains('hidden')) return;
  if ($('workspace-view').classList.contains('hidden')) return;

  if (e.key in SPAN_KEYS) {
    e.preventDefault();
    selectSpanSec(SPAN_KEYS[e.key]);
  } else if (e.code === 'Space') {
    e.preventDefault();
    if (capturing) toggleFreezeView();
  } else if (e.key === 'l' || e.key === 'L') {
    setLogScale(!scope.logScale);
  } else if (e.key === 'r' || e.key === 'R') {
    if (capturing) {
      scope.fitLive();
      highlightSpanButton(scope.getViewSpanSeconds());
    }
  }
});

/* ---------------- Power & Dialog Controls ---------------- */
document.querySelectorAll<HTMLButtonElement>('.pwr-btn').forEach((btn) => {
  btn.addEventListener('click', async () => {
    if (!usb.isConnected()) return;
    try {
      await usb.setVoutMode(Number(btn.dataset.vout));
      syncUiFromInfo(await usb.getInfo());
    } catch (err) {
      appendLog(0, 'sys', `[PWR ERR] ${(err as Error).message}`);
    }
  });
});

function selectRateOption(mode: 1 | 2): void {
  if (capturing) return;
  streamRateMode = mode;
  $('btn-rate-1k').classList.toggle('active', mode === 1);
  $('btn-rate-10k').classList.toggle('active', mode === 2);
}
$('btn-rate-1k').addEventListener('click', () => selectRateOption(1));
$('btn-rate-10k').addEventListener('click', () => selectRateOption(2));

$('btn-csv').addEventListener('click', () => {
  if (scope.getTotalSamples() === 0) return;
  const csv = scope.exportCsv();
  const blob = new Blob([csv], { type: 'text/csv;charset=utf-8' });
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = `ampcat-${new Date().toISOString().replace(/[:.]/g, '-')}.csv`;
  a.click();
});

$('chk-auto5v').addEventListener('change', async () => {
  if (!usb.isConnected() || !lastInfo) return;
  await usb.setVoutMode(lastInfo.voutMode, $<HTMLInputElement>('chk-auto5v').checked ? 1 : 0);
});

$('sel-ocp').addEventListener('change', async () => {
  if (!usb.isConnected()) return;
  const ma = Number($<HTMLSelectElement>('sel-ocp').value);
  await usb.setOcp(ma > 0, ma > 0 ? ma : 3000, 2);
  $('ocp-flag').classList.add('hidden');
});

document.querySelectorAll<HTMLButtonElement>('.mux-btn').forEach((btn) => {
  btn.addEventListener('click', async () => {
    if (!usb.isConnected()) return;
    await usb.setDataMux(Number(btn.dataset.mux), Number($<HTMLSelectElement>('sel-baud').value));
    syncUiFromInfo(await usb.getInfo());
  });
});

$('sel-baud').addEventListener('change', async () => {
  if (!usb.isConnected() || lastInfo?.muxMode !== 2) return;
  await usb.setDataMux(2, Number($<HTMLSelectElement>('sel-baud').value));
});

$('sel-range').addEventListener('change', async () => {
  if (!usb.isConnected()) return;
  await usb.setRangeMode(Number($<HTMLSelectElement>('sel-range').value));
});

$('btn-cal-zero').addEventListener('click', async () => {
  if (!usb.isConnected()) return;
  try {
    const [zl, zm, zh] = await usb.calibrateZero();
    appendLog(0, 'sys', `[CAL] 归零完成: low=${zl.toFixed(3)}mV mid=${zm.toFixed(3)}mV high=${zh.toFixed(3)}mV`);
    syncUiFromInfo(await usb.getInfo());
  } catch (err) {
    appendLog(0, 'sys', `[CAL ERR] ${(err as Error).message}`);
  }
});

$('rng-led').addEventListener('input', () => {
  $('lbl-led-val').textContent = `${$<HTMLInputElement>('rng-led').value}%`;
});
$('rng-led').addEventListener('change', async () => {
  if (!usb.isConnected()) return;
  await usb.setLedBrightness(Number($<HTMLInputElement>('rng-led').value));
});

$('btn-clear-log').addEventListener('click', () => { $('event-log').innerHTML = ''; });

async function sendUartLine(): Promise<void> {
  const inp = $<HTMLInputElement>('uart-tx-input');
  if (!usb.isConnected() || !inp.value) return;
  await usb.sendUartTx(inp.value + '\r\n');
  appendLog(0, 'uart', `> ${inp.value}`);
  inp.value = '';
}
$('btn-uart-send').addEventListener('click', () => void sendUartLine());
$('uart-tx-input').addEventListener('keydown', (e) => {
  if (e.key === 'Enter') void sendUartLine();
});

/* ---------------- WebUSB OTA Firmware Upgrade ---------------- */
function setOtaProgress(p: OtaProgress): void {
  $('ota-progress-wrap').classList.remove('hidden');
  $('ota-progress-bar').style.width = `${Math.max(0, Math.min(100, p.percent))}%`;
  $('ota-status-text').textContent = p.message;
}

function updateOtaUi(): void {
  const badge = $<HTMLButtonElement>('ota-badge');
  const tabDot = $('tab-ota-dot');
  const curEl = $('ota-cur-ver');
  const latestEl = $('ota-latest-ver');
  const notesEl = $('ota-notes');
  const btnOnline = $<HTMLButtonElement>('btn-ota-online');
  const btnLocal = $<HTMLButtonElement>('btn-ota-local');

  curEl.textContent = lastInfo ? `v${lastInfo.fwVersion}` : '未连接（支持 Bootloader 救砖直刷）';

  if (!latestManifest) {
    latestEl.textContent = '暂无线上固件';
    notesEl.textContent = '';
    badge.classList.add('hidden');
    tabDot.classList.add('hidden');
    btnOnline.disabled = true;
    btnLocal.disabled = otaBusy;
    return;
  }

  latestEl.textContent = `v${latestManifest.version} · ${(latestManifest.size / 1024).toFixed(1)} KB`;
  notesEl.textContent = latestManifest.notes ? `更新说明：${latestManifest.notes}` : '';

  const hasUpdate = Boolean(lastInfo && latestManifest.versionCode > lastInfo.fwVersionCode);
  if (hasUpdate) {
    badge.textContent = `可升级 v${latestManifest.version}`;
    badge.classList.remove('hidden');
    tabDot.classList.remove('hidden');
    btnOnline.textContent = `升级到 v${latestManifest.version}`;
  } else {
    badge.classList.add('hidden');
    tabDot.classList.add('hidden');
    btnOnline.textContent = lastInfo ? `重新刷入 v${latestManifest.version}` : `刷入 v${latestManifest.version}`;
  }

  btnOnline.disabled = otaBusy;
  btnLocal.disabled = otaBusy;
}

async function finishFlashOnBootloader(blDev: USBDevice, bin: Uint8Array): Promise<void> {
  const res = await flashFirmwareToBootloader(blDev, bin, setOtaProgress);
  setOtaProgress({
    phase: 'done',
    message: `升级成功！CRC32=${res.crcHex}（耗时 ${res.elapsedSec.toFixed(2)}s），正在重连设备…`,
    percent: 100,
  });
  appendLog(0, 'sys', `[OTA] 刷入成功 (${bin.length} B, CRC32=${res.crcHex}, BL v${res.blVer})`);
  pendingOtaBin = null;
  $('ota-picker-row').classList.add('hidden');

  usb.setAutoReconnect(true);
  connectError.textContent = '';
  connectButton.textContent = '连接设备';
  let reconnectError: unknown;
  // Wait up to 4s for new App to enumerate and reconnect cleanly
  for (let i = 0; i < 20; i++) {
    await new Promise((r) => setTimeout(r, 200));
    if (usb.isConnected()) break;
    try {
      const ok = await usb.tryAutoReconnect();
      if (ok) {
        await onConnected();
        break;
      }
    } catch (err) {
      reconnectError = err;
    }
  }
  if (!lastInfo && reconnectError) {
    showConnectionError(reconnectError);
    connectButton.textContent = '重新连接';
  }
  setOtaProgress({
    phase: 'done',
    message: lastInfo
      ? `升级完成！当前运行固件 v${lastInfo.fwVersion}`
      : `刷入完成！${connectError.textContent || '请返回连接页重新连接设备。'}`,
    percent: 100,
  });
}

async function startOtaWithBinary(bin: Uint8Array): Promise<void> {
  if (otaBusy) return;
  otaBusy = true;
  pendingOtaBin = bin;
  $('ota-picker-row').classList.add('hidden');
  updateOtaUi();

  try {
    if (usb.isConnected()) {
      setOtaProgress({ phase: 'reboot', message: '正在重启设备进入 Bootloader…', percent: 3 });
      await usb.enterBootloader();
      setConnectedState(false);
      await new Promise((r) => setTimeout(r, 350));
    }
    setOtaProgress({ phase: 'connect', message: '等待 AmpCat Bootloader 就绪…', percent: 5 });
    const blDev = await waitForBootloaderDevice(5000);
    await finishFlashOnBootloader(blDev, bin);
  } catch (err) {
    if (err instanceof NeedsBootloaderPickerError) {
      $('ota-picker-row').classList.remove('hidden');
      setOtaProgress({ phase: 'connect', message: err.message, percent: 5 });
    } else {
      setOtaProgress({ phase: 'connect', message: `升级失败：${(err as Error).message}`, percent: 0 });
      appendLog(0, 'sys', `[OTA ERR] ${(err as Error).message}`);
    }
  } finally {
    otaBusy = false;
    updateOtaUi();
  }
}

$('ota-badge').addEventListener('click', () => openSettings('tab-ota'));

$('btn-ota-online').addEventListener('click', async () => {
  if (otaBusy) return;
  try {
    setOtaProgress({ phase: 'reboot', message: '正在核对最新固件清单…', percent: 1 });
    const fresh = await fetchFirmwareManifest();
    if (fresh) {
      latestManifest = fresh;
      updateOtaUi();
    }
    if (!latestManifest) throw new Error('未获取到线上固件清单');
    setOtaProgress({ phase: 'reboot', message: `正在下载 v${latestManifest.version} 固件并校验…`, percent: 2 });
    const bin = await fetchFirmwareBinary(latestManifest);
    await startOtaWithBinary(bin);
  } catch (err) {
    setOtaProgress({ phase: 'connect', message: `下载失败：${(err as Error).message}`, percent: 0 });
  }
});

$('btn-ota-pick').addEventListener('click', async () => {
  if (!pendingOtaBin || otaBusy) return;
  otaBusy = true;
  updateOtaUi();
  try {
    const blDev = await pickBootloaderDevice();
    $('ota-picker-row').classList.add('hidden');
    await finishFlashOnBootloader(blDev, pendingOtaBin);
  } catch (err) {
    setOtaProgress({ phase: 'connect', message: `升级失败：${(err as Error).message}`, percent: 0 });
  } finally {
    otaBusy = false;
    updateOtaUi();
  }
});

$('btn-ota-local').addEventListener('click', () => {
  const inp = $<HTMLInputElement>('inp-ota-file');
  inp.value = '';
  inp.click();
});

$('inp-ota-file').addEventListener('change', async () => {
  const inp = $<HTMLInputElement>('inp-ota-file');
  const file = inp.files?.[0];
  if (!file) return;
  const bin = new Uint8Array(await file.arrayBuffer());
  await startOtaWithBinary(bin);
});

// Check latest online firmware manifest on load
void fetchFirmwareManifest().then((m) => {
  latestManifest = m;
  updateOtaUi();
});

// Auto-reconnect on load
if (!usb.isSupported()) {
  $('welcome-desc').textContent = '当前浏览器不支持 WebUSB，请使用 Chrome 或 Edge 浏览器打开。';
  connectButton.disabled = true;
} else {
  void connectMonitor('startup');
}
