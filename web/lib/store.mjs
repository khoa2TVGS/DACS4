import { mkdirSync, readFileSync, writeFileSync, existsSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { round1 } from './analytics.mjs';

const __dirname = dirname(fileURLToPath(import.meta.url));
const DEFAULT_DATA_FILE = join(__dirname, '..', 'data', 'state.json');

export const DEFAULT_DEVICE_ID = 'weather_station_01';

export function defaultConfig(deviceId = DEFAULT_DEVICE_ID) {
  return {
    device_id: deviceId,
    version: 1,
    city: 'Da Nang',
    location: 'da_nang',
    lat: 16.0544,
    lon: 108.2022,
    sleep_min: 15,
    eink_note: '',
    thresholds: {
      max_indoor_temp: 33,
      max_indoor_humidity: 75,
      min_battery_pct: 20,
      pressure_drop_hpa: 2.5,
    },
    updated_at: new Date().toISOString(),
  };
}

// Seed realistic 24h Da Nang telemetry matching Weather_Station_EInk.ino fields & Grafana capture
export function buildSampleHistory(deviceId = DEFAULT_DEVICE_ID, count = 48, nowMs = Date.now()) {
  const rows = [];
  const stepMs = 30 * 60 * 1000;
  for (let i = count - 1; i >= 0; i--) {
    const ts = new Date(nowMs - i * stepMs);
    const phase = (count - 1 - i) / count;
    const diurnal = Math.sin((phase * 2 - 0.35) * Math.PI);
    const outdoorTemp = round1(30.2 + diurnal * 3.1 + Math.cos(i * 0.7) * 0.3);
    const indoorTemp = round1(outdoorTemp + 2.3 - diurnal * 0.7);
    const outdoorHum = round1(Math.min(95, Math.max(58, 78 - diurnal * 11)));
    const indoorHum = round1(Math.min(86, Math.max(54, 68 - diurnal * 5)));
    const pressure = round1(1005.4 - phase * 2.4 + Math.sin(i * 0.4) * 0.35);
    const rain = i <= 4 ? round1(0.2 + (4 - i) * 0.08) : 0;
    const clouds = Math.round(Math.min(95, Math.max(20, 48 + phase * 32)));
    const windSpeed = round1(1.8 + Math.abs(Math.sin(i * 0.5)) * 2.1);
    const windDir = Math.round((215 + i * 7) % 360);
    const weatherCode = rain > 0.3 ? 61 : clouds > 70 ? 3 : clouds > 40 ? 2 : 1;
    const battery = Math.max(12, Math.round(92 - phase * 14));
    const rssi = -36 - Math.round(Math.abs(Math.sin(i * 0.6)) * 18);

    rows.push({
      timestamp: ts.toISOString(),
      device: deviceId,
      location: 'da_nang',
      outdoor_temp: outdoorTemp,
      outdoor_humidity: outdoorHum,
      apparent_temp: round1(outdoorTemp + 2.1),
      rain_mm: rain,
      cloud_cover: clouds,
      wind_speed: windSpeed,
      wind_direction: windDir,
      weather_code: weatherCode,
      indoor_temp: indoorTemp,
      indoor_humidity: indoorHum,
      pressure_hpa: pressure,
      battery_pct: battery,
      wifi_rssi: rssi,
      boot_count: count - i + 10,
      wake_button: i === 0 ? false : i % 17 === 0,
      data_ok: true,
    });
  }
  return rows;
}

export function validateConfigPatch(input, current) {
  const errors = {};
  const next = structuredClone(current);

  if (input.city !== undefined) {
    const city = String(input.city).trim();
    if (city.length < 1 || city.length > 24) {
      errors.city = 'City must be 1 to 24 characters so it fits the E-Ink header.';
    } else {
      next.city = city;
      next.location = city.toLowerCase().replace(/[^a-z0-9]+/g, '_').replace(/^_|_$/g, '') || 'custom';
    }
  }

  if (input.lat !== undefined) {
    const lat = Number(input.lat);
    if (!Number.isFinite(lat) || lat < -90 || lat > 90) {
      errors.lat = 'Latitude must be between -90 and 90.';
    } else {
      next.lat = Math.round(lat * 10000) / 10000;
    }
  }

  if (input.lon !== undefined) {
    const lon = Number(input.lon);
    if (!Number.isFinite(lon) || lon < -180 || lon > 180) {
      errors.lon = 'Longitude must be between -180 and 180.';
    } else {
      next.lon = Math.round(lon * 10000) / 10000;
    }
  }

  if (input.sleep_min !== undefined) {
    const sleep = Number(input.sleep_min);
    if (!Number.isInteger(sleep) || sleep < 1 || sleep > 1440) {
      errors.sleep_min = 'Sleep interval must be an integer between 1 and 1440 minutes.';
    } else {
      next.sleep_min = sleep;
    }
  }

  if (input.eink_note !== undefined) {
    const note = String(input.eink_note).trim();
    if (note.length > 42 || /[^\x20-\x7E]/.test(note)) {
      errors.eink_note = 'E-Ink note must be ASCII only and at most 42 characters.';
    } else {
      next.eink_note = note;
    }
  }

  if (input.thresholds && typeof input.thresholds === 'object') {
    const t = input.thresholds;
    if (t.max_indoor_temp !== undefined) {
      const v = Number(t.max_indoor_temp);
      if (!Number.isFinite(v) || v < 10 || v > 60) errors.max_indoor_temp = 'Max indoor temp must be 10 to 60 C.';
      else next.thresholds.max_indoor_temp = round1(v);
    }
    if (t.max_indoor_humidity !== undefined) {
      const v = Number(t.max_indoor_humidity);
      if (!Number.isFinite(v) || v < 20 || v > 100) errors.max_indoor_humidity = 'Max humidity must be 20 to 100%.';
      else next.thresholds.max_indoor_humidity = Math.round(v);
    }
    if (t.min_battery_pct !== undefined) {
      const v = Number(t.min_battery_pct);
      if (!Number.isFinite(v) || v < 5 || v > 90) errors.min_battery_pct = 'Low battery alert must be 5 to 90%.';
      else next.thresholds.min_battery_pct = Math.round(v);
    }
    if (t.pressure_drop_hpa !== undefined) {
      const v = Number(t.pressure_drop_hpa);
      if (!Number.isFinite(v) || v < 0.5 || v > 15) errors.pressure_drop_hpa = 'Pressure drop alert must be 0.5 to 15 hPa.';
      else next.thresholds.pressure_drop_hpa = round1(v);
    }
  }

  if (Object.keys(errors).length > 0) {
    return { ok: false, errors };
  }

  next.version = (current.version || 0) + 1;
  next.updated_at = new Date().toISOString();
  return { ok: true, config: next };
}

export function validateTelemetryPayload(body, deviceId, fallbackLocation = 'da_nang') {
  const num = (key, min, max, fallback = null) => {
    const raw = body[key];
    if (raw === undefined || raw === null || raw === '') return fallback;
    const v = Number(raw);
    if (!Number.isFinite(v) || v < min || v > max) return NaN;
    return v;
  };

  const indoorTemp = num('indoor_temp', -40, 85);
  const indoorHum = num('indoor_humidity', 0, 100);
  const pressure = num('pressure_hpa', 800, 1100);
  const outdoorTemp = num('outdoor_temp', -50, 65, indoorTemp);
  const outdoorHum = num('outdoor_humidity', 0, 100, indoorHum);
  const apparentTemp = num('apparent_temp', -60, 75, outdoorTemp);
  const rainMm = num('rain_mm', 0, 500, 0);
  const cloudCover = num('cloud_cover', 0, 100, 0);
  const windSpeed = num('wind_speed', 0, 150, 0);
  const windDir = num('wind_direction', -1, 360, -1);
  const weatherCode = num('weather_code', -1, 99, 0);
  const batteryPct = num('battery_pct', 0, 100, 100);
  const wifiRssi = num('wifi_rssi', -120, 0, -55);
  const bootCount = num('boot_count', 0, 1_000_000, 1);

  const required = { indoor_temp: indoorTemp, indoor_humidity: indoorHum, pressure_hpa: pressure };
  for (const [k, v] of Object.entries(required)) {
    if (v === null || Number.isNaN(v)) {
      return { ok: false, error: `Invalid or missing field: ${k}` };
    }
  }
  const all = [outdoorTemp, outdoorHum, apparentTemp, rainMm, cloudCover, windSpeed, windDir, weatherCode, batteryPct, wifiRssi, bootCount];
  if (all.some((v) => Number.isNaN(v))) {
    return { ok: false, error: 'One or more numeric telemetry fields are out of valid range.' };
  }

  return {
    ok: true,
    reading: {
      timestamp: body.timestamp && !Number.isNaN(Date.parse(body.timestamp))
        ? new Date(body.timestamp).toISOString()
        : new Date().toISOString(),
      device: deviceId,
      location: String(body.location || fallbackLocation).slice(0, 32),
      outdoor_temp: round1(outdoorTemp),
      outdoor_humidity: round1(outdoorHum),
      apparent_temp: round1(apparentTemp),
      rain_mm: Math.round(rainMm * 100) / 100,
      cloud_cover: Math.round(cloudCover),
      wind_speed: round1(windSpeed),
      wind_direction: Math.round(windDir),
      weather_code: Math.round(weatherCode),
      indoor_temp: round1(indoorTemp),
      indoor_humidity: round1(indoorHum),
      pressure_hpa: round1(pressure),
      battery_pct: Math.round(batteryPct),
      wifi_rssi: Math.round(wifiRssi),
      boot_count: Math.round(bootCount),
      wake_button: Boolean(body.wake_button),
      data_ok: body.data_ok !== false,
    },
  };
}

// shortcut: JSON file store instead of SQLite/Postgres, upgrade when multi-user or concurrent writes are needed
export function createStore(filePath = DEFAULT_DATA_FILE) {
  let state = loadState(filePath);

  function save() {
    mkdirSync(dirname(filePath), { recursive: true });
    writeFileSync(filePath, JSON.stringify(state, null, 2), 'utf8');
  }

  function getConfig(deviceId = DEFAULT_DEVICE_ID) {
    if (!state.configs[deviceId]) {
      state.configs[deviceId] = defaultConfig(deviceId);
      save();
    }
    return state.configs[deviceId];
  }

  function updateConfig(deviceId, patch) {
    const current = getConfig(deviceId);
    const res = validateConfigPatch(patch, current);
    if (!res.ok) return res;
    state.configs[deviceId] = res.config;
    save();
    return res;
  }

  function getHistory(deviceId = DEFAULT_DEVICE_ID, rangeHours = 24) {
    if (!state.telemetry[deviceId] || state.telemetry[deviceId].length === 0) {
      state.telemetry[deviceId] = buildSampleHistory(deviceId);
      save();
    }
    const cutoff = Date.now() - rangeHours * 3600 * 1000;
    const filtered = state.telemetry[deviceId].filter((r) => Date.parse(r.timestamp) >= cutoff);
    return filtered.length > 0 ? filtered : state.telemetry[deviceId].slice(-24);
  }

  function appendReading(deviceId, reading) {
    if (!state.telemetry[deviceId]) {
      state.telemetry[deviceId] = buildSampleHistory(deviceId);
    }
    state.telemetry[deviceId].push(reading);
    if (state.telemetry[deviceId].length > 500) {
      state.telemetry[deviceId] = state.telemetry[deviceId].slice(-500);
    }
    save();
    return reading;
  }

  return { getConfig, updateConfig, getHistory, appendReading };
}

function loadState(filePath) {
  if (existsSync(filePath)) {
    try {
      const parsed = JSON.parse(readFileSync(filePath, 'utf8'));
      if (parsed && typeof parsed === 'object') {
        return {
          configs: parsed.configs ?? {},
          telemetry: parsed.telemetry ?? {},
        };
      }
    } catch {
      // Corrupt state file falls back to clean defaults
    }
  }
  return {
    configs: { [DEFAULT_DEVICE_ID]: defaultConfig(DEFAULT_DEVICE_ID) },
    telemetry: { [DEFAULT_DEVICE_ID]: buildSampleHistory(DEFAULT_DEVICE_ID) },
  };
}
