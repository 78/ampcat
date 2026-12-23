import './style.css';
import {
  DeviceInfo,
  fmtChargeUah,
  fmtCurrent,
  fmtEnergyUwh,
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
let lastSeq: number | null = null;
let droppedPkts = 0;
let lastInfo: DeviceInfo | null = null;
let latestManifest: FirmwareManifest | null = null;
let otaBusy = false;
let pendingOtaBin: Uint8Array | null = null;

/* ---------------- Theme Management (auto / light / dark, follows OS by default) ---------------- */
type ThemePref = 'auto' | 'light' | 'dark';
const osDarkQuery = window.matchMedia('(prefers-color-scheme: dark)');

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
  document.querySelectorAll<HTMLButtonElement>('.theme-btn').forEach((b) => {
    b.classList.toggle('active', b.dataset.theme === pref);
  });
}

document.querySelectorAll<HTMLButtonElement>('.theme-btn').forEach((btn) => {
  btn.addEventListener('click', (e) => {
    e.stopPropagation();
    const pref = (btn.dataset.theme as ThemePref) ?? 'auto';
    applyTheme(pref);
  });
});

osDarkQuery.addEventListener('change', () => {
  const saved = (localStorage.getItem('ampcat-theme') as ThemePref | null) ?? 'auto';
  if (saved === 'auto') applyTheme('auto');
});

applyTheme((localStorage.getItem('ampcat-theme') as ThemePref | null) ?? 'auto');

/* ---------------- Floating Menu & Modal Dialogs ---------------- */
function closeMenu(): void {
  $('more-menu').classList.add('hidden');
  $('btn-more').classList.remove('btn-active');
}

function closeModals(): void {
  if (otaBusy) return;
  $('modal-backdrop').classList.add('hidden');
  document.querySelectorAll('.modal').forEach((m) => m.classList.add('hidden'));
}

function openModal(id: string): void {
  closeMenu();
  document.querySelectorAll('.modal').forEach((m) => m.classList.add('hidden'));
  $(id).classList.remove('hidden');
  $('modal-backdrop').classList.remove('hidden');
}

$('btn-more').addEventListener('click', (e) => {
  e.stopPropagation();
  const menu = $('more-menu');
  const open = menu.classList.toggle('hidden') === false;
  $('btn-more').classList.toggle('btn-active', open);
});

document.addEventListener('click', (e) => {
  const wrap = document.querySelector('.menu-wrap');
  if (wrap && !wrap.contains(e.target as Node)) {
    closeMenu();
  }
});

document.querySelectorAll<HTMLButtonElement>('.menu-item[data-dialog]').forEach((item) => {
  item.addEventListener('click', () => {
    const dlgId = item.dataset.dialog;
    if (dlgId) openModal(dlgId);
  });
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
  /* Show 3.3V / 3.7V buttons ONLY when Cat-Tail probe is attached */
  const showLowV = state === 2;
  document.querySelectorAll<HTMLButtonElement>('.cattail-only').forEach((b) => {
    b.classList.toggle('hidden', !showLowV);
  });
}

function updateMenuHints(): void {
  const ocpVal = Number($<HTMLSelectElement>('sel-ocp').value);
  $('menu-hint-power').textContent = ocpVal > 0 ? `OCP ${ocpVal}mA` : 'OCP 关闭';
  const muxNames = ['Hi-Z', 'USB 2.0', 'UART4'];
  const activeMux = document.querySelector<HTMLButtonElement>('.mux-btn.active');
  $('menu-hint-mux').textContent = muxNames[Number(activeMux?.dataset.mux ?? 0)] ?? 'Hi-Z';
  $('menu-hint-hw').textContent = streamRateMode === 2 ? '10 kSPS' : '1 kSPS';
}

function highlightSpanButton(sec: number): void {
  document.querySelectorAll<HTMLButtonElement>('.span-btn').forEach((b) => {
    const bSec = Number(b.dataset.sec);
    b.classList.toggle('active', Math.abs(bSec - sec) < Math.max(0.2, sec * 0.05));
  });
  $('lbl-window-span').textContent =
    sec < 60
      ? `${sec < 10 ? sec.toFixed(1).replace(/\.0$/, '') : Math.round(sec)}s`
      : `${(sec / 60).toFixed(1).replace(/\.0$/, '')}m`;
}

function syncUiFromInfo(info: DeviceInfo): void {
  lastInfo = info;
  $('conn-meta').textContent = `v${info.fwVersion} · ${info.usbHs ? '480M' : '12M'}`;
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
  updateMenuHints();
  updateOtaUi();
}

function setConnectedState(connected: boolean): void {
  const btn = $<HTMLButtonElement>('btn-connect');
  btn.textContent = connected ? '断开' : '连接设备';
  btn.classList.toggle('btn-danger', connected);
  btn.classList.toggle('btn-primary', !connected);

  $('status-dot').className = 'status-dot ' + (connected ? 'dot-on' : 'dot-off');

  for (const id of ['btn-blackbox', 'btn-csv', 'btn-reboot-dut', 'btn-cal-zero', 'uart-tx-input', 'btn-uart-send']) {
    $<HTMLButtonElement>(id).disabled = !connected;
  }
  if (!connected) {
    lastInfo = null;
    $('conn-meta').textContent = '未连接';
    updateAttachBadge(0);
    updateOtaUi();
  }
}

async function onConnected(): Promise<void> {
  setConnectedState(true);
  lastSeq = null;
  droppedPkts = 0;
  try {
    const info = await usb.getInfo();
    syncUiFromInfo(info);
    appendLog(info.uptimeMs, 'sys', `[USB] 已连接 AmpCat v${info.fwVersion} (${info.usbHs ? '480M HS' : '12M FS'})`);
    await usb.setStream(streamRateMode);
  } catch (err) {
    appendLog(0, 'sys', `[ERR] ${(err as Error).message}`);
  }
}

usb.onDisconnect = () => {
  setConnectedState(false);
  appendLog(0, 'sys', '[USB] 设备已断开');
};
usb.onAutoConnect = () => void onConnected();

usb.onStream = (pkt: StreamPacket) => {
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

  $('lbl-avg-title').textContent = isSel ? '框选区间平均电流' : '当前视野平均电流';
  $('lbl-energy-title').textContent = isSel ? '框选累计电量' : '视野累计电量';

  if (!active) {
    $('val-avg').textContent = '--';
    $('val-minmax').textContent = '-- / --';
    $('val-power').textContent = '--';
    $('val-charge').textContent = '--';
    return;
  }

  $('val-avg').textContent = fmtCurrent(active.avgUa);
  $('sub-avg').textContent = isSel
    ? `框选时长 ${active.dtSec.toFixed(3)}s · 按 Esc 取消框选`
    : `统计范围 ${active.dtSec.toFixed(1)}s (${active.count.toLocaleString()} 点)`;

  $('val-minmax').textContent = `${fmtCurrent(active.maxUa)} / ${fmtCurrent(active.baselineUa)}`;
  const swingUa = Math.max(0, active.maxUa - active.baselineUa);
  const crest = active.avgUa >= 1 ? `${(active.maxUa / active.avgUa).toFixed(1)}×` : '--';
  $('sub-minmax').textContent = `去波峰波谷均值 · 峰谷差 ${fmtCurrent(swingUa)} · 峰均比 ${crest}`;
  $('range-pill').textContent = active.lastRange === 0 ? 'µA 档' : active.lastRange === 1 ? 'mA 档' : 'A 档';

  $('val-power').textContent = fmtPowerMw(active.avgMw);
  $('sub-power').textContent = `平均总线电压 ${active.avgV.toFixed(3)} V`;

  $('val-charge').textContent = fmtChargeUah(active.chargeUah);
  $('lbl-dt').textContent = `${active.dtSec.toFixed(active.dtSec < 10 ? 2 : 1)}s`;
  $('sub-charge').textContent = `能量 ${fmtEnergyUwh(active.energyUwh)} · 估算1h≈${fmtChargeUah(active.avgUa)}`;

  const totalSec = (scope.getTotalSamples() / scope.getSampleRate()).toFixed(0);
  $('scope-stats').textContent = `已缓存 ${totalSec}s · ${droppedPkts > 0 ? `丢包 ${droppedPkts} · ` : ''}1–7切视野 · Shift框选`;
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
    $('scope-mode-label').textContent = '';
    highlightSpanButton(scope.getViewSpanSeconds());
  } else {
    scope.setFollowLive(false);
  }
});

/* ---------------- Main Controls ---------------- */
$('btn-connect').addEventListener('click', async () => {
  if (usb.isConnected()) {
    try { await usb.setStream(0); } catch { /* ignore */ }
    await usb.disconnect();
    setConnectedState(false);
    return;
  }
  try {
    await usb.connect();
    await onConnected();
  } catch (err) {
    appendLog(0, 'sys', `[ERR] ${(err as Error).message}`);
  }
});

function toggleFreezeView(): void {
  if (scope.followLive) {
    scope.setFollowLive(false);
  } else {
    scope.fitLive();
    $('scope-mode-label').textContent = '';
    highlightSpanButton(scope.getViewSpanSeconds());
  }
}

async function selectSpanSec(sec: number): Promise<void> {
  const cachedSec = scope.getTotalSamples() / scope.getSampleRate();
  if (sec >= 600 && usb.isConnected() && (scope.getSampleRate() > 1000 || cachedSec < 120)) {
    try {
      const entries = await usb.getBlackbox();
      if (entries.length > 0) {
        scope.showBlackbox(entries);
        highlightSpanButton(600);
        $('scope-mode-label').textContent = `片内黑匣子（最近 ${entries.length}s，点击其他视野返回实时）`;
        return;
      }
    } catch {
      // fall back
    }
  }
  $('scope-mode-label').textContent = '';
  scope.setViewSpanSeconds(sec);
}

document.querySelectorAll<HTMLButtonElement>('.span-btn').forEach((btn) => {
  btn.addEventListener('click', () => void selectSpanSec(Number(btn.dataset.sec)));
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
    if (!$('more-menu').classList.contains('hidden')) {
      closeMenu();
      return;
    }
    scope.clearSelection();
    return;
  }
  const tag = (e.target as HTMLElement)?.tagName;
  if (tag === 'INPUT' || tag === 'SELECT' || tag === 'TEXTAREA') return;
  if (!$('modal-backdrop').classList.contains('hidden')) return;

  if (e.key in SPAN_KEYS) {
    e.preventDefault();
    void selectSpanSec(SPAN_KEYS[e.key]);
  } else if (e.code === 'Space') {
    e.preventDefault();
    toggleFreezeView();
  } else if (e.key === 'l' || e.key === 'L') {
    setLogScale(!scope.logScale);
  } else if (e.key === 'r' || e.key === 'R') {
    scope.fitLive();
    $('scope-mode-label').textContent = '';
    highlightSpanButton(scope.getViewSpanSeconds());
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

async function switchRate(mode: 1 | 2): Promise<void> {
  streamRateMode = mode;
  lastSeq = null;
  droppedPkts = 0;
  $('btn-rate-1k').classList.toggle('active', mode === 1);
  $('btn-rate-10k').classList.toggle('active', mode === 2);
  scope.setSampleRate(mode === 2 ? 10000 : 1000);
  updateMenuHints();
  if (usb.isConnected()) await usb.setStream(mode);
}
$('btn-rate-1k').addEventListener('click', () => void switchRate(1));
$('btn-rate-10k').addEventListener('click', () => void switchRate(2));

$('btn-blackbox').addEventListener('click', async () => {
  closeMenu();
  if (scope.isBlackboxView()) {
    scope.showBlackbox(null);
    $('scope-mode-label').textContent = '';
    return;
  }
  try {
    const entries = await usb.getBlackbox();
    scope.showBlackbox(entries);
    $('scope-mode-label').textContent = `片内黑匣子（最近 ${entries.length}s，点击任意视野返回实时）`;
  } catch (err) {
    appendLog(0, 'sys', `[ERR] ${(err as Error).message}`);
  }
});

$('btn-csv').addEventListener('click', () => {
  closeMenu();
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

$('btn-reboot-dut').addEventListener('click', async () => {
  if (!usb.isConnected()) return;
  await usb.coldReboot(200, true);
  closeModals();
});

$('sel-ocp').addEventListener('change', async () => {
  updateMenuHints();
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
  const menuHint = $('menu-hint-ota');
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
    menuHint.textContent = '离线';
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
    menuHint.textContent = `有新版本 v${latestManifest.version}`;
    btnOnline.textContent = `升级到 v${latestManifest.version}`;
  } else {
    badge.classList.add('hidden');
    menuHint.textContent = lastInfo ? '已是最新' : `v${latestManifest.version}`;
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
    } catch {
      // still enumerating
    }
  }
  setOtaProgress({
    phase: 'done',
    message: lastInfo
      ? `升级完成！当前运行固件 v${lastInfo.fwVersion}`
      : '刷入完成！请点击右上角「连接设备」。',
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

$('ota-badge').addEventListener('click', () => openModal('dlg-ota'));

$('btn-ota-online').addEventListener('click', async () => {
  if (!latestManifest || otaBusy) return;
  try {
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
  $('conn-meta').textContent = '请使用 Chrome / Edge 打开';
} else {
  void usb.tryAutoReconnect().then((ok) => {
    if (ok) void onConnected();
  });
}
