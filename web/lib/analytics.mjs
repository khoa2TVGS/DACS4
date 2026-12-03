const WMO_LABELS = {
  0: 'Clear sky',
  1: 'Mainly clear',
  2: 'Partly cloudy',
  3: 'Overcast',
  45: 'Foggy',
  48: 'Rime fog',
  51: 'Light drizzle',
  53: 'Drizzle',
  55: 'Dense drizzle',
  56: 'Freezing drizzle',
  57: 'Heavy freezing drizzle',
  61: 'Slight rain',
  63: 'Moderate rain',
  65: 'Heavy rain',
  66: 'Freezing rain',
  67: 'Heavy freezing rain',
  71: 'Light snow',
  73: 'Snow fall',
  75: 'Heavy snow',
  77: 'Snow grains',
  80: 'Rain showers',
  81: 'Moderate showers',
  82: 'Violent showers',
  85: 'Snow showers',
  86: 'Heavy snow showers',
  95: 'Thunderstorm',
  96: 'Thunderstorm with hail',
  99: 'Severe thunderstorm',
};

const COMPASS = ['N', 'NE', 'E', 'SE', 'S', 'SW', 'W', 'NW'];

export function wmoDescription(code) {
  return WMO_LABELS[Number(code)] ?? 'Unknown';
}

export function windCompass(deg) {
  if (!Number.isFinite(deg) || deg < 0) return '--';
  return COMPASS[Math.floor(((deg + 22.5) % 360) / 45)];
}

export function rssiToBars(rssi) {
  if (!Number.isFinite(rssi)) return 0;
  if (rssi > -55) return 4;
  if (rssi > -65) return 3;
  if (rssi > -75) return 2;
  if (rssi > -85) return 1;
  return 0;
}

// Magnus formula for dew point (deg C)
export function calcDewPoint(tempC, rh) {
  if (!Number.isFinite(tempC) || !Number.isFinite(rh) || rh <= 0) return null;
  const clampedRh = Math.min(100, Math.max(1, rh));
  const a = 17.625;
  const b = 243.04;
  const alpha = Math.log(clampedRh / 100) + (a * tempC) / (b + tempC);
  return round1((b * alpha) / (a - alpha));
}

// Rothfusz regression (valid for >= 27 C and >= 40% RH; falls back to tempC otherwise)
export function calcHeatIndex(tempC, rh) {
  if (!Number.isFinite(tempC) || !Number.isFinite(rh)) return null;
  if (tempC < 27 || rh < 40) return round1(tempC);
  const tF = (tempC * 9) / 5 + 32;
  const hiF =
    -42.379 +
    2.04901523 * tF +
    10.14333127 * rh -
    0.22475541 * tF * rh -
    0.00683783 * tF * tF -
    0.05481717 * rh * rh +
    0.00122874 * tF * tF * rh +
    0.00085282 * tF * rh * rh -
    0.00000199 * tF * tF * rh * rh;
  return round1(((hiF - 32) * 5) / 9);
}

// Barometric pressure change over ~3 hours predicts local weather shifts
export function calcPressureTrend(history) {
  if (!Array.isArray(history) || history.length < 2) {
    return { delta3h: 0, direction: 'steady', forecast: 'Stable local pressure' };
  }
  const latest = history[history.length - 1];
  const latestMs = Date.parse(latest.timestamp);
  const targetMs = latestMs - 3 * 3600 * 1000;

  let ref = history[0];
  let bestDiff = Math.abs(Date.parse(ref.timestamp) - targetMs);
  for (let i = 1; i < history.length - 1; i++) {
    const diff = Math.abs(Date.parse(history[i].timestamp) - targetMs);
    if (diff < bestDiff) {
      bestDiff = diff;
      ref = history[i];
    }
  }

  const delta = round1(latest.pressure_hpa - ref.pressure_hpa);
  if (delta <= -3.0) {
    return { delta3h: delta, direction: 'falling fast', forecast: 'Rapid pressure drop: storm or heavy rain likely' };
  }
  if (delta <= -1.2) {
    return { delta3h: delta, direction: 'falling', forecast: 'Pressure falling: cloud cover or rain approaching' };
  }
  if (delta >= 2.0) {
    return { delta3h: delta, direction: 'rising', forecast: 'Pressure rising: clearing skies expected' };
  }
  return { delta3h: delta, direction: 'steady', forecast: 'Pressure steady: current conditions likely to hold' };
}

// Linear trend over recent indoor samples to estimate next 1h temperature
// shortcut: OLS over last 8 readings instead of full ML pipeline, upgrade when multi-week InfluxDB data exists
export function projectNextHourTemp(history) {
  if (!Array.isArray(history) || history.length < 3) return null;
  const slice = history.slice(-8);
  const t0 = Date.parse(slice[0].timestamp);
  const points = slice
    .map((p) => ({ x: (Date.parse(p.timestamp) - t0) / 3600000, y: p.indoor_temp }))
    .filter((p) => Number.isFinite(p.x) && Number.isFinite(p.y));
  if (points.length < 3) return null;

  const n = points.length;
  const meanX = points.reduce((s, p) => s + p.x, 0) / n;
  const meanY = points.reduce((s, p) => s + p.y, 0) / n;
  let num = 0;
  let den = 0;
  for (const p of points) {
    num += (p.x - meanX) * (p.y - meanY);
    den += (p.x - meanX) ** 2;
  }
  if (den < 1e-6) return round1(meanY);
  const slope = Math.max(-3, Math.min(3, num / den));
  const lastX = points[points.length - 1].x;
  const intercept = meanY - slope * meanX;
  return round1(intercept + slope * (lastX + 1));
}

export function analyzeTelemetry(history, config) {
  if (!Array.isArray(history) || history.length === 0) {
    return {
      dewPoint: null,
      heatIndex: null,
      thermalDelta: null,
      comfortLabel: 'No data',
      nextHourIndoorTemp: null,
      pressureTrend: { delta3h: 0, direction: 'steady', forecast: 'Waiting for readings' },
      einkAdvice: 'Waiting for telemetry',
      alerts: [],
    };
  }

  const latest = history[history.length - 1];
  const dewPoint = calcDewPoint(latest.indoor_temp, latest.indoor_humidity);
  const heatIndex = calcHeatIndex(latest.indoor_temp, latest.indoor_humidity);
  const thermalDelta = round1(latest.indoor_temp - latest.outdoor_temp);
  const pressureTrend = calcPressureTrend(history);
  const nextHourIndoorTemp = projectNextHourTemp(history);

  let comfortLabel = 'Comfortable';
  if (latest.indoor_humidity >= 75 || (dewPoint !== null && dewPoint >= 24)) {
    comfortLabel = 'Muggy, high mold risk';
  } else if (heatIndex !== null && heatIndex >= 33) {
    comfortLabel = 'Warm heat load';
  } else if (latest.indoor_humidity < 35) {
    comfortLabel = 'Dry air';
  }

  const th = config?.thresholds ?? {};
  const alerts = [];
  if (Number.isFinite(th.max_indoor_temp) && latest.indoor_temp >= th.max_indoor_temp) {
    alerts.push({
      level: 'warning',
      metric: 'Indoor temperature',
      message: `Indoor ${latest.indoor_temp.toFixed(1)} C reached threshold ${th.max_indoor_temp} C.`,
    });
  }
  if (Number.isFinite(th.max_indoor_humidity) && latest.indoor_humidity >= th.max_indoor_humidity) {
    alerts.push({
      level: 'warning',
      metric: 'Indoor humidity',
      message: `Indoor humidity ${Math.round(latest.indoor_humidity)}% exceeds ${th.max_indoor_humidity}% mold limit.`,
    });
  }
  if (Number.isFinite(th.min_battery_pct) && latest.battery_pct <= th.min_battery_pct) {
    alerts.push({
      level: latest.battery_pct <= 10 ? 'critical' : 'warning',
      metric: 'Battery',
      message: `Battery at ${latest.battery_pct}% (threshold ${th.min_battery_pct}%). Check Li-Po or ADC calibration.`,
    });
  }
  if (Number.isFinite(th.pressure_drop_hpa) && pressureTrend.delta3h <= -Math.abs(th.pressure_drop_hpa)) {
    alerts.push({
      level: 'critical',
      metric: 'Barometer',
      message: `Pressure dropped ${Math.abs(pressureTrend.delta3h)} hPa in 3h. Storm conditions possible.`,
    });
  }
  if (thermalDelta >= 2.2) {
    alerts.push({
      level: 'info',
      metric: 'Sensor thermal bias',
      message: `BME280 reads +${thermalDelta.toFixed(1)} C above outdoor. Check ESP32 self-heating isolation.`,
    });
  }

  const customNote = (config?.eink_note ?? '').trim();
  const einkAdvice = customNote || buildCompactAdvice(latest, pressureTrend, alerts);

  return {
    dewPoint,
    heatIndex,
    thermalDelta,
    comfortLabel,
    nextHourIndoorTemp,
    pressureTrend,
    einkAdvice,
    alerts,
  };
}

function buildCompactAdvice(latest, pressureTrend, alerts) {
  if (pressureTrend.delta3h <= -2.5) return 'Pressure falling: rain likely';
  if (latest.rain_mm >= 0.3) return `Rain ${latest.rain_mm.toFixed(1)}mm: carry umbrella`;
  if (latest.indoor_humidity >= 75) return 'High humidity: ventilate room';
  if (alerts.some((a) => a.metric === 'Battery')) return `Low battery (${latest.battery_pct}%): charge soon`;
  if (latest.indoor_temp >= 32) return 'Warm room: improve airflow';
  return 'Conditions stable';
}

export function readingsToCsv(rows) {
  const cols = [
    'timestamp',
    'device',
    'location',
    'outdoor_temp',
    'outdoor_humidity',
    'apparent_temp',
    'rain_mm',
    'cloud_cover',
    'wind_speed',
    'wind_direction',
    'weather_code',
    'indoor_temp',
    'indoor_humidity',
    'pressure_hpa',
    'battery_pct',
    'wifi_rssi',
    'boot_count',
    'wake_button',
    'data_ok',
  ];
  const escape = (v) => {
    const s = v === null || v === undefined ? '' : String(v);
    return /[",\n\r]/.test(s) ? `"${s.replaceAll('"', '""')}"` : s;
  };
  const lines = [cols.join(',')];
  for (const row of rows) {
    lines.push(cols.map((c) => escape(row[c])).join(','));
  }
  return `${lines.join('\n')}\n`;
}

export function round1(n) {
  return Math.round(n * 10) / 10;
}
