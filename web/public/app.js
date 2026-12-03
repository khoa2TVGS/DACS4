const DEVICE_ID = 'weather_station_01';
const TZ = 'Asia/Ho_Chi_Minh';

const state = {
  range: '24h',
  metric: 'temp',
  data: null,
};

const timeFmt = new Intl.DateTimeFormat('en-GB', {
  timeZone: TZ,
  hour: '2-digit',
  minute: '2-digit',
  hour12: false,
});

const dateFmt = new Intl.DateTimeFormat('en-GB', {
  timeZone: TZ,
  weekday: 'short',
  day: 'numeric',
  month: 'numeric',
  year: 'numeric',
});

const fullFmt = new Intl.DateTimeFormat('en-GB', {
  timeZone: TZ,
  day: '2-digit',
  month: '2-digit',
  hour: '2-digit',
  minute: '2-digit',
  hour12: false,
});

// ---- Theme preference (3-state in settings, meta[name="color-scheme"] source of truth) ----
const colorSchemeMeta = document.querySelector('meta[name="color-scheme"]');
const darkQuery = window.matchMedia('(prefers-color-scheme: dark)');
const systemThemeLabel = document.getElementById('theme-system-label');

function getStoredScheme() {
  try {
    const v = localStorage.getItem('color-scheme');
    return v === 'light' || v === 'dark' ? v : null;
  } catch {
    return null;
  }
}

function applyScheme(value) {
  const mode = value === 'light' || value === 'dark' ? value : null;
  colorSchemeMeta.content = mode ?? 'light dark';
  try {
    if (mode) localStorage.setItem('color-scheme', mode);
    else localStorage.removeItem('color-scheme');
  } catch {}
  syncThemeInputs();
}

function syncThemeInputs() {
  const stored = getStoredScheme();
  const sysNow = darkQuery.matches ? 'dark' : 'light';
  systemThemeLabel.textContent = `System (Currently ${sysNow})`;
  const active = stored ?? 'system';
  const radio = document.querySelector(`input[name="theme"][value="${active}"]`);
  if (radio) radio.checked = true;
}

darkQuery.addEventListener('change', syncThemeInputs);
window.addEventListener('storage', (e) => {
  if (e.key === 'color-scheme') {
    colorSchemeMeta.content = getStoredScheme() ?? 'light dark';
    syncThemeInputs();
  }
});

// ---- Modal dialog + closedby fallback ----
const settingsDialog = document.getElementById('settings-dialog');
const settingsForm = document.getElementById('settings-form');
const formStatus = document.getElementById('form-status');

if (!('closedBy' in HTMLDialogElement.prototype)) {
  const outside = (e, dialog) => {
    const r = dialog.getBoundingClientRect();
    return e.clientX < r.left || e.clientX > r.right || e.clientY < r.top || e.clientY > r.bottom;
  };
  let pressedOutside = false;
  settingsDialog.addEventListener('pointerdown', (e) => {
    pressedOutside = outside(e, settingsDialog);
  });
  settingsDialog.addEventListener('pointerup', (e) => {
    if (pressedOutside && outside(e, settingsDialog)) settingsDialog.close();
  });
}

settingsDialog.addEventListener('close', () => {
  settingsDialog.returnValue = '';
});

document.getElementById('open-settings').addEventListener('click', () => {
  populateSettingsForm();
  syncThemeInputs();
  formStatus.textContent = '';
  settingsDialog.showModal();
});

document.getElementById('close-settings').addEventListener('click', () => settingsDialog.close('cancel'));
document.getElementById('cancel-settings').addEventListener('click', () => settingsDialog.close('cancel'));

// ---- Accessible post-interaction validation (aria-invalid + live announcer + fallback) ----
const announcer = document.createElement('div');
announcer.setAttribute('aria-live', 'polite');
announcer.classList.add('visually-hidden');
document.body.append(announcer);

let announceTimer;
let announcedField;
const flagged = new WeakSet();
const announced = new WeakSet();
const supportsUserInvalid = CSS.supports('selector(:user-invalid)');
const dirtyState = new WeakMap();

function linkError(el, shown) {
  const errorId = el.dataset.error;
  if (!errorId) return;
  const ids = (el.getAttribute('aria-describedby') || '').split(/\s+/).filter((id) => id && id !== errorId);
  if (shown) ids.push(errorId);
  if (ids.length) el.setAttribute('aria-describedby', ids.join(' '));
  else el.removeAttribute('aria-describedby');
}

function announceError(el) {
  const error = document.getElementById(el.dataset.error);
  if (!error) return;
  const label = el.labels?.[0] ? `${el.labels[0].textContent.trim()}: ` : '';
  clearTimeout(announceTimer);
  announcer.textContent = '';
  announcedField = el;
  announceTimer = setTimeout(() => {
    announcer.textContent = label + error.textContent.trim();
  }, 500);
}

function syncFieldAria(el, shouldAnnounce = false) {
  if (!el.matches?.('input, select, textarea')) return;
  const isInvalid = supportsUserInvalid
    ? el.matches(':user-invalid')
    : el.classList.contains('user-invalid-fallback');
  if (isInvalid) {
    if (shouldAnnounce && !announced.has(el)) {
      announceError(el);
      announced.add(el);
    }
    el.setAttribute('aria-invalid', 'true');
    linkError(el, true);
    flagged.add(el);
  } else if (flagged.has(el) || el.getAttribute('aria-invalid') !== 'true') {
    el.setAttribute('aria-invalid', 'false');
    linkError(el, false);
    flagged.delete(el);
    announced.delete(el);
    if (announcedField === el) {
      clearTimeout(announceTimer);
      announcer.textContent = '';
    }
  }
}

settingsForm.querySelectorAll('input').forEach((el) => syncFieldAria(el));

settingsForm.addEventListener('blur', (e) => {
  const el = e.target;
  if (!supportsUserInvalid && el.checkValidity) {
    const st = dirtyState.get(el) || { interacted: false, blurred: false };
    st.blurred = true;
    dirtyState.set(el, st);
    if (st.interacted) el.classList.toggle('user-invalid-fallback', !el.validity.valid);
  }
  syncFieldAria(el, true);
}, true);

settingsForm.addEventListener('input', (e) => {
  const el = e.target;
  if (!supportsUserInvalid && el.checkValidity) {
    const st = dirtyState.get(el) || { interacted: false, blurred: false };
    st.interacted = true;
    dirtyState.set(el, st);
    if (st.blurred) el.classList.toggle('user-invalid-fallback', !el.validity.valid);
  }
  if (el.hasAttribute('aria-invalid')) syncFieldAria(el);
});

settingsForm.addEventListener('invalid', (e) => {
  const el = e.target;
  if (!supportsUserInvalid) {
    dirtyState.set(el, { interacted: true, blurred: true });
    el.classList.add('user-invalid-fallback');
  }
  announced.add(el);
  syncFieldAria(el);
}, true);

// ---- Data loading & actions ----
async function loadDashboard() {
  const res = await fetch(`/api/dashboard?device=${encodeURIComponent(DEVICE_ID)}&range=${encodeURIComponent(state.range)}`);
  if (!res.ok) throw new Error(`HTTP ${res.status}`);
  state.data = await res.json();
  renderAll();
}

function renderAll() {
  const { latest, history, analytics, config, source, influx_error } = state.data;
  const exportLink = document.getElementById('export-csv');
  exportLink.href = `/api/export.csv?device=${encodeURIComponent(DEVICE_ID)}&range=${encodeURIComponent(state.range)}`;

  const syncLabel = latest ? timeFmt.format(new Date(latest.timestamp)) : '--:--';
  document.getElementById('header-meta').textContent = `${config.city}, synced ${syncLabel}`;
  document.getElementById('data-source-note').textContent =
    source === 'influxdb'
      ? 'InfluxDB Cloud live'
      : influx_error
        ? `Local store (${influx_error})`
        : 'Local store (sample + simulator)';

  if (latest) {
    setText('indoor-temp', latest.indoor_temp.toFixed(1));
    setText('indoor-hum', `${Math.round(latest.indoor_humidity)}%`);
    setText('indoor-press', `${latest.pressure_hpa.toFixed(1)} hPa`);
    setText('indoor-comfort', analytics.comfortLabel);
    setText('dew-point', analytics.dewPoint !== null ? `${analytics.dewPoint.toFixed(1)} °C` : '--');
    setText('heat-index', analytics.heatIndex !== null ? `${analytics.heatIndex.toFixed(1)} °C` : '--');
    setText('next-hour-temp', analytics.nextHourIndoorTemp !== null ? `${analytics.nextHourIndoorTemp.toFixed(1)} °C` : '--');
    setText(
      'thermal-delta',
      analytics.thermalDelta !== null
        ? `${analytics.thermalDelta >= 0 ? '+' : ''}${analytics.thermalDelta.toFixed(1)} °C`
        : '--'
    );

    setText('outdoor-temp', latest.outdoor_temp.toFixed(1));
    setText('outdoor-desc', latest.weather_text);
    setText('apparent-temp', `${latest.apparent_temp.toFixed(1)} °C`);
    setText('outdoor-hum', `${Math.round(latest.outdoor_humidity)}%`);
    setText('rain-mm', `${latest.rain_mm.toFixed(1)} mm`);
    setText('cloud-cover', `${Math.round(latest.cloud_cover)}%`);
    setText('wind-speed', `${latest.wind_speed.toFixed(1)} m/s`);
    setText('wind-dir', `${latest.wind_compass} (${latest.wind_direction}°)`);

    setText('hw-battery', `${latest.battery_pct}%`);
    setText('hw-rssi', `${latest.wifi_rssi} dBm`);
    setText('hw-boots', `#${latest.boot_count}`);
    setText('hw-wake', latest.wake_button ? 'Manual button' : 'Timer wake');
    setText('hw-sleep', `${config.sleep_min} min`);
    setText('hw-sync', syncLabel);
  }

  setText('config-version', `Config v${config.version}`);
  setText('baro-forecast', `${analytics.pressureTrend.forecast} (3h delta: ${analytics.pressureTrend.delta3h >= 0 ? '+' : ''}${analytics.pressureTrend.delta3h.toFixed(1)} hPa)`);

  const alertList = document.getElementById('alert-list');
  alertList.replaceChildren();
  if (analytics.alerts.length === 0) {
    const li = document.createElement('li');
    li.className = 'alert-nominal';
    li.textContent = 'All readings within configured limits.';
    alertList.append(li);
  } else {
    for (const a of analytics.alerts) {
      const li = document.createElement('li');
      li.className = `alert-${a.level}`;
      const strong = document.createElement('span');
      strong.className = 'alert-metric';
      strong.textContent = `${a.metric}: `;
      li.append(strong, a.message);
      alertList.append(li);
    }
  }

  document.getElementById('config-json').textContent = JSON.stringify(config, null, 2);

  renderEInkMirror(latest, config, analytics);
  renderTrendChart(history);
  renderReadingsTable(history, config);
}

// ---- Exact 296x128 monochrome E-Ink hardware mirror (3x scale canvas for crisp legibility) ----
function renderEInkMirror(latest, config, analytics) {
  const canvas = document.getElementById('eink-canvas');
  const ctx = canvas.getContext('2d');
  ctx.save();
  ctx.scale(3, 3);

  // Paper background and outer frame matching Weather_Station_EInk.ino
  ctx.fillStyle = '#e9ece4';
  ctx.fillRect(0, 0, 296, 128);
  ctx.strokeStyle = '#111312';
  ctx.lineWidth = 1;
  ctx.strokeRect(0.5, 0.5, 295, 127);

  ctx.fillStyle = '#111312';
  ctx.textBaseline = 'top';

  if (!latest) {
    ctx.font = 'bold 14px monospace';
    ctx.fillText('Waiting for ESP32 data...', 48, 56);
    ctx.restore();
    return;
  }

  // Header row
  ctx.font = '700 13px monospace';
  ctx.fillText(config.city.slice(0, 14), 6, 4);

  const d = new Date(latest.timestamp);
  const dateText = dateFmt.format(d).replace(',', '');
  ctx.font = '600 9px monospace';
  ctx.fillText(dateText, 118, 6);
  ctx.fillText(`Bat:${latest.battery_pct}%`, 242, 6);

  ctx.fillText(latest.weather_text.slice(0, 22), 6, 19);
  const bars = latest.wifi_rssi > -55 ? 4 : latest.wifi_rssi > -65 ? 3 : latest.wifi_rssi > -75 ? 2 : latest.wifi_rssi > -85 ? 1 : 0;
  ctx.fillText(`WiFi${'|'.repeat(bars)}`, 242, 19);

  // Horizontal divider y = 31
  ctx.beginPath();
  ctx.moveTo(0, 31.5);
  ctx.lineTo(296, 31.5);
  ctx.stroke();

  // Left: Outdoor
  ctx.font = '600 9px monospace';
  ctx.fillText('Outdoor:', 6, 35);
  ctx.font = '700 24px monospace';
  ctx.fillText(`${latest.outdoor_temp.toFixed(1)}°C`, 16, 46);
  ctx.font = '600 9px monospace';
  ctx.fillText(`Feels:${latest.apparent_temp.toFixed(1)}°C`, 6, 74);
  ctx.fillText(`Humidity:${Math.round(latest.outdoor_humidity)}%`, 6, 85);

  // Center vertical divider x = 168
  ctx.beginPath();
  ctx.moveTo(168.5, 32);
  ctx.lineTo(168.5, 98);
  ctx.stroke();

  // Right: Indoor
  ctx.font = '600 9px monospace';
  ctx.fillText('Indoor:', 174, 35);
  ctx.font = '700 18px monospace';
  ctx.fillText(`${latest.indoor_temp.toFixed(1)}°C`, 184, 49);
  ctx.font = '600 9px monospace';
  ctx.fillText(`Humidity:${Math.round(latest.indoor_humidity)}%`, 174, 74);
  ctx.fillText(`Pressure:${latest.pressure_hpa.toFixed(1)}hPa`, 174, 85);

  // Footer divider y = 98
  ctx.beginPath();
  ctx.moveTo(0, 98.5);
  ctx.lineTo(296, 98.5);
  ctx.stroke();

  // Footer metrics + DACS4 advice line
  ctx.font = '600 9px monospace';
  ctx.fillText(`Rain:${latest.rain_mm.toFixed(1)}mm`, 6, 102);
  ctx.fillText(`Clouds:${Math.round(latest.cloud_cover)}%`, 82, 102);
  ctx.fillText(`Wind:${latest.wind_speed.toFixed(1)}m/s`, 154, 102);
  ctx.fillText(`Dir:${latest.wind_compass}`, 236, 102);

  const hhmm = timeFmt.format(d);
  ctx.fillText(`[${hhmm}]`, 6, 115);
  const advice = (analytics.einkAdvice || '').slice(0, 29);
  ctx.fillText(advice, 54, 115);
  ctx.fillText(latest.wake_button ? 'MAN' : 'AUTO', 260, 115);

  ctx.restore();
}

// ---- Lightweight interactive SVG time-series chart ----
function renderTrendChart(history) {
  const svg = document.getElementById('trend-svg');
  const legend = document.getElementById('chart-legend');
  const summary = document.getElementById('chart-summary');
  const tooltip = document.getElementById('chart-tooltip');
  tooltip.hidden = true;
  svg.replaceChildren();
  legend.replaceChildren();

  if (!history || history.length < 2) {
    summary.textContent = 'Need at least two readings to render trend lines.';
    return;
  }

  const metricDefs = {
    temp: {
      summary: 'Indoor BME280 vs Outdoor Open-Meteo temperature (°C)',
      unit: '°C',
      series: [
        { key: 'indoor_temp', label: 'Indoor temp', cls: 'chart-series-primary', colorVar: 'var(--indoor-line)' },
        { key: 'outdoor_temp', label: 'Outdoor temp', cls: 'chart-series-secondary', colorVar: 'var(--outdoor-line)' },
      ],
    },
    humidity: {
      summary: 'Indoor BME280 vs Outdoor Open-Meteo relative humidity (%)',
      unit: '%',
      series: [
        { key: 'indoor_humidity', label: 'Indoor humidity', cls: 'chart-series-primary', colorVar: 'var(--indoor-line)' },
        { key: 'outdoor_humidity', label: 'Outdoor humidity', cls: 'chart-series-secondary', colorVar: 'var(--outdoor-line)' },
      ],
    },
    pressure: {
      summary: 'Indoor barometric pressure trend (hPa)',
      unit: ' hPa',
      series: [
        { key: 'pressure_hpa', label: 'Barometric pressure', cls: 'chart-series-primary', colorVar: 'var(--accent)' },
      ],
    },
  };

  const def = metricDefs[state.metric];
  summary.textContent = def.summary;

  for (const s of def.series) {
    const item = document.createElement('span');
    item.className = 'legend-item';
    const sw = document.createElement('span');
    sw.className = 'legend-swatch';
    sw.style.backgroundColor = s.colorVar;
    item.append(sw, s.label);
    legend.append(item);
  }

  const wrapWidth = Math.round(svg.parentElement?.clientWidth || 920);
  const W = Math.max(320, wrapWidth);
  const isCompact = W < 520;
  const H = isCompact ? 220 : 280;
  svg.setAttribute('viewBox', `0 0 ${W} ${H}`);
  const pad = { top: 18, right: 16, bottom: 32, left: isCompact ? 46 : 56 };
  const plotW = W - pad.left - pad.right;
  const plotH = H - pad.top - pad.bottom;

  const vals = history.flatMap((row) => def.series.map((s) => row[s.key])).filter(Number.isFinite);
  let minV = Math.min(...vals);
  let maxV = Math.max(...vals);
  if (maxV - minV < 1) {
    minV -= 1;
    maxV += 1;
  } else {
    const margin = (maxV - minV) * 0.12;
    minV -= margin;
    maxV += margin;
  }

  const xAt = (i) => pad.left + (i / (history.length - 1)) * plotW;
  const yAt = (v) => pad.top + ((maxV - v) / (maxV - minV)) * plotH;

  const ns = 'http://www.w3.org/2000/svg';
  const el = (tag, attrs = {}) => {
    const node = document.createElementNS(ns, tag);
    for (const [k, v] of Object.entries(attrs)) node.setAttribute(k, String(v));
    return node;
  };

  // Horizontal gridlines + Y labels
  const ticks = 4;
  for (let i = 0; i <= ticks; i++) {
    const v = minV + ((maxV - minV) * i) / ticks;
    const y = yAt(v);
    svg.append(el('line', { x1: pad.left, x2: W - pad.right, y1: y, y2: y, class: 'chart-grid-line' }));
    const label = el('text', { x: pad.left - 8, y: y + 4, 'text-anchor': 'end', class: 'chart-axis-text' });
    label.textContent = `${v.toFixed(1)}`;
    svg.append(label);
  }

  // X axis labels (fewer ticks on narrow screens so labels never collide)
  const xTicks = Math.min(isCompact ? 3 : 5, history.length - 1);
  for (let i = 0; i <= xTicks; i++) {
    const idx = Math.round((i / xTicks) * (history.length - 1));
    const x = xAt(idx);
    const anchor = i === 0 ? 'start' : i === xTicks ? 'end' : 'middle';
    const label = el('text', { x, y: H - 10, 'text-anchor': anchor, class: 'chart-axis-text' });
    label.textContent = timeFmt.format(new Date(history[idx].timestamp));
    svg.append(label);
  }

  // Series paths
  for (const s of def.series) {
    const d = history
      .map((row, idx) => `${idx === 0 ? 'M' : 'L'}${xAt(idx).toFixed(1)},${yAt(row[s.key]).toFixed(1)}`)
      .join(' ');
    const path = el('path', { d, class: s.cls });
    if (state.metric === 'pressure') path.style.stroke = 'var(--accent)';
    svg.append(path);
  }

  // Interactive hover crosshair
  const crosshair = el('line', {
    x1: pad.left,
    x2: pad.left,
    y1: pad.top,
    y2: H - pad.bottom,
    stroke: 'var(--accent)',
    'stroke-width': 1,
    'stroke-dasharray': '3 3',
    visibility: 'hidden',
  });
  svg.append(crosshair);

  const hit = el('rect', { x: pad.left, y: pad.top, width: plotW, height: plotH, fill: 'transparent' });
  hit.addEventListener('pointermove', (e) => {
    const rect = svg.getBoundingClientRect();
    const svgX = ((e.clientX - rect.left) / rect.width) * W;
    const ratio = Math.min(1, Math.max(0, (svgX - pad.left) / plotW));
    const idx = Math.round(ratio * (history.length - 1));
    const row = history[idx];
    const cx = xAt(idx);
    crosshair.setAttribute('x1', cx.toFixed(1));
    crosshair.setAttribute('x2', cx.toFixed(1));
    crosshair.setAttribute('visibility', 'visible');
    const lines = [fullFmt.format(new Date(row.timestamp))];
    for (const s of def.series) {
      lines.push(`${s.label}: ${row[s.key].toFixed(1)}${def.unit}`);
    }
    tooltip.textContent = lines.join(' | ');
    tooltip.hidden = false;
  });
  hit.addEventListener('pointerleave', () => {
    crosshair.setAttribute('visibility', 'hidden');
    tooltip.hidden = true;
  });
  svg.append(hit);
}

// ---- Responsive readings table ----
function renderReadingsTable(history, config) {
  const tbody = document.getElementById('readings-tbody');
  tbody.replaceChildren();
  const minBat = config.thresholds?.min_battery_pct ?? 20;
  const recent = [...history].reverse().slice(0, 24);

  for (const row of recent) {
    const tr = document.createElement('tr');
    const th = document.createElement('th');
    th.scope = 'row';
    th.textContent = fullFmt.format(new Date(row.timestamp));

    const cells = [
      `${row.indoor_temp.toFixed(1)} °C`,
      `${row.outdoor_temp.toFixed(1)} °C`,
      `${Math.round(row.indoor_humidity)}% / ${Math.round(row.outdoor_humidity)}%`,
      `${row.pressure_hpa.toFixed(1)} hPa`,
      `${row.rain_mm.toFixed(1)} mm / ${row.wind_speed.toFixed(1)} m/s`,
      `${row.battery_pct}%`,
      row.wake_button ? 'Manual' : 'Timer',
    ];

    tr.append(th);
    cells.forEach((val, idx) => {
      const td = document.createElement('td');
      td.textContent = val;
      if (idx === 5 && row.battery_pct <= minBat) td.className = 'status-low';
      tr.append(td);
    });
    tbody.append(tr);
  }
}

// ---- Settings form & ESP32 wake simulator ----
function populateSettingsForm() {
  const cfg = state.data?.config;
  if (!cfg) return;
  settingsForm.elements.city.value = cfg.city;
  settingsForm.elements.sleep_min.value = cfg.sleep_min;
  settingsForm.elements.lat.value = cfg.lat;
  settingsForm.elements.lon.value = cfg.lon;
  settingsForm.elements.eink_note.value = cfg.eink_note || '';
  settingsForm.elements.max_indoor_temp.value = cfg.thresholds.max_indoor_temp;
  settingsForm.elements.max_indoor_humidity.value = cfg.thresholds.max_indoor_humidity;
  settingsForm.elements.min_battery_pct.value = cfg.thresholds.min_battery_pct;
  settingsForm.elements.pressure_drop_hpa.value = cfg.thresholds.pressure_drop_hpa;
  settingsForm.querySelectorAll('input').forEach((el) => {
    el.classList.remove('user-invalid-fallback');
    syncFieldAria(el);
  });
}

settingsForm.addEventListener('change', (e) => {
  if (e.target.name === 'theme') {
    applyScheme(e.target.value);
  }
});

settingsForm.addEventListener('submit', async (e) => {
  e.preventDefault();
  if (!settingsForm.checkValidity()) {
    const firstBad = settingsForm.querySelector(':invalid');
    if (firstBad) firstBad.focus();
    return;
  }

  formStatus.textContent = 'Saving config...';
  const payload = {
    city: settingsForm.elements.city.value,
    sleep_min: Number(settingsForm.elements.sleep_min.value),
    lat: Number(settingsForm.elements.lat.value),
    lon: Number(settingsForm.elements.lon.value),
    eink_note: settingsForm.elements.eink_note.value,
    thresholds: {
      max_indoor_temp: Number(settingsForm.elements.max_indoor_temp.value),
      max_indoor_humidity: Number(settingsForm.elements.max_indoor_humidity.value),
      min_battery_pct: Number(settingsForm.elements.min_battery_pct.value),
      pressure_drop_hpa: Number(settingsForm.elements.pressure_drop_hpa.value),
    },
  };

  try {
    const res = await fetch(`/api/device/${encodeURIComponent(DEVICE_ID)}/config`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload),
    });
    const out = await res.json();
    if (!res.ok) {
      formStatus.textContent = out.error || 'Could not save settings.';
      return;
    }
    await loadDashboard();
    settingsDialog.close('save');
  } catch {
    formStatus.textContent = 'Network error while saving settings.';
  }
});

document.getElementById('simulate-wake').addEventListener('click', async () => {
  const statusEl = document.getElementById('simulate-status');
  const latest = state.data?.latest;
  if (!latest) return;

  statusEl.textContent = 'Posting wake telemetry...';
  const jitter = (scale) => (Math.random() - 0.5) * scale;
  const payload = {
    outdoor_temp: Number((latest.outdoor_temp + jitter(0.8)).toFixed(1)),
    outdoor_humidity: Math.min(100, Math.max(20, Math.round(latest.outdoor_humidity + jitter(4)))),
    apparent_temp: Number((latest.apparent_temp + jitter(0.8)).toFixed(1)),
    rain_mm: Number(Math.max(0, latest.rain_mm + jitter(0.3)).toFixed(1)),
    cloud_cover: Math.min(100, Math.max(0, Math.round(latest.cloud_cover + jitter(8)))),
    wind_speed: Number(Math.max(0, latest.wind_speed + jitter(0.6)).toFixed(1)),
    wind_direction: (latest.wind_direction + Math.round(jitter(20)) + 360) % 360,
    weather_code: latest.weather_code,
    indoor_temp: Number((latest.indoor_temp + jitter(0.6)).toFixed(1)),
    indoor_humidity: Math.min(100, Math.max(20, Math.round(latest.indoor_humidity + jitter(3)))),
    pressure_hpa: Number((latest.pressure_hpa + jitter(0.5)).toFixed(1)),
    battery_pct: Math.max(5, latest.battery_pct - 1),
    wifi_rssi: Math.min(-30, Math.max(-85, Math.round(latest.wifi_rssi + jitter(4)))),
    boot_count: latest.boot_count + 1,
    wake_button: true,
    data_ok: true,
  };

  try {
    const res = await fetch(`/api/device/${encodeURIComponent(DEVICE_ID)}/telemetry`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload),
    });
    if (!res.ok) throw new Error('Ingest failed');
    const out = await res.json();
    await loadDashboard();
    statusEl.textContent = out.influx_written
      ? `Cycle #${payload.boot_count} saved to InfluxDB and local store.`
      : `Cycle #${payload.boot_count} recorded locally.`;
  } catch {
    statusEl.textContent = 'Failed to record simulated wake cycle.';
  }
});

// ---- Segmented controls ----
document.querySelectorAll('input[name="range"]').forEach((input) => {
  input.addEventListener('change', () => {
    if (!input.checked) return;
    state.range = input.value;
    loadDashboard().catch(() => {});
  });
});

document.querySelectorAll('input[name="metric"]').forEach((input) => {
  input.addEventListener('change', () => {
    if (!input.checked) return;
    state.metric = input.value;
    if (state.data) renderTrendChart(state.data.history);
  });
});

function setText(id, value) {
  const node = document.getElementById(id);
  if (node) node.textContent = value;
}

const chartWrap = document.querySelector('.chart-canvas-wrap');
if (chartWrap && 'ResizeObserver' in window) {
  let lastWidth = 0;
  new ResizeObserver(() => {
    const w = Math.round(chartWrap.clientWidth);
    if (state.data && w > 0 && Math.abs(w - lastWidth) > 20) {
      lastWidth = w;
      renderTrendChart(state.data.history);
    }
  }).observe(chartWrap);
}

syncThemeInputs();
loadDashboard().catch(() => {
  setText('header-meta', 'Offline, could not reach backend');
});
