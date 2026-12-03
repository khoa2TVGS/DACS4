const RANGE_TO_FLUX = {
  '6h': '-6h',
  '24h': '-24h',
  '7d': '-7d',
};

export function createInfluxClient(env = process.env) {
  const url = (env.INFLUXDB_URL || '').replace(/\/+$/, '');
  const org = (env.INFLUXDB_ORG || '').trim();
  const bucket = (env.INFLUXDB_BUCKET || 'weather_station').trim();
  const token = (env.INFLUXDB_TOKEN || '').trim();

  const configured = Boolean(url && token && !token.includes('YOUR_') && !url.includes('YOUR_'));

  async function queryHistory(deviceId, rangeKey = '24h') {
    if (!configured) return null;
    const range = RANGE_TO_FLUX[rangeKey] || '-24h';
    const safeDevice = escapeFluxString(deviceId);
    const safeBucket = escapeFluxString(bucket);
    const flux = [
      `from(bucket: "${safeBucket}")`,
      `  |> range(start: ${range})`,
      `  |> filter(fn: (r) => r._measurement == "weather_station" and r.device == "${safeDevice}")`,
      `  |> pivot(rowKey: ["_time"], columnKey: ["_field"], valueColumn: "_value")`,
      `  |> sort(columns: ["_time"])`,
      `  |> limit(n: 300)`,
    ].join('\n');

    const endpoint = `${url}/api/v2/query${org ? `?org=${encodeURIComponent(org)}` : ''}`;
    const res = await fetch(endpoint, {
      method: 'POST',
      headers: {
        Authorization: `Token ${token}`,
        'Content-Type': 'application/vnd.flux',
        Accept: 'application/csv',
      },
      body: flux,
      signal: AbortSignal.timeout(6000),
    });

    if (!res.ok) {
      throw new Error(`InfluxDB query HTTP ${res.status}`);
    }
    const csv = await res.text();
    return parseInfluxPivotCsv(csv, deviceId);
  }

  async function writeReading(r) {
    if (!configured) return false;
    const endpoint = `${url}/api/v2/write?bucket=${encodeURIComponent(bucket)}&precision=s${org ? `&org=${encodeURIComponent(org)}` : ''}`;
    const tags = `weather_station,device=${escapeTag(r.device)},location=${escapeTag(r.location)}`;
    const fields = [
      `outdoor_temp=${r.outdoor_temp}`,
      `outdoor_humidity=${r.outdoor_humidity}`,
      `apparent_temp=${r.apparent_temp}`,
      `rain_mm=${r.rain_mm}`,
      `cloud_cover=${r.cloud_cover}`,
      `wind_speed=${r.wind_speed}`,
      `wind_direction=${r.wind_direction}i`,
      `weather_code=${r.weather_code}i`,
      `indoor_temp=${r.indoor_temp}`,
      `indoor_humidity=${r.indoor_humidity}`,
      `pressure_hpa=${r.pressure_hpa}`,
      `battery_pct=${r.battery_pct}i`,
      `wifi_rssi=${r.wifi_rssi}i`,
      `boot_count=${r.boot_count}i`,
      `wake_button=${r.wake_button ? 'true' : 'false'}`,
      `data_ok=${r.data_ok ? 'true' : 'false'}`,
    ].join(',');
    const unixSec = Math.floor(Date.parse(r.timestamp) / 1000);
    const body = `${tags} ${fields} ${unixSec}`;

    const res = await fetch(endpoint, {
      method: 'POST',
      headers: {
        Authorization: `Token ${token}`,
        'Content-Type': 'text/plain; charset=utf-8',
      },
      body,
      signal: AbortSignal.timeout(5000),
    });
    return res.ok;
  }

  return { configured, queryHistory, writeReading };
}

export function parseInfluxPivotCsv(csvText, fallbackDevice = 'weather_station_01') {
  const rows = [];
  let headers = null;

  for (const rawLine of csvText.split(/\r?\n/)) {
    const line = rawLine.trim();
    if (!line || line.startsWith('#')) continue;
    const cells = splitCsvLine(line);
    if (!headers || cells[1] === 'result') {
      headers = cells;
      continue;
    }
    const obj = {};
    for (let i = 0; i < headers.length; i++) {
      if (headers[i]) obj[headers[i]] = cells[i] ?? '';
    }
    if (!obj._time) continue;
    rows.push({
      timestamp: new Date(obj._time).toISOString(),
      device: obj.device || fallbackDevice,
      location: obj.location || 'da_nang',
      outdoor_temp: toNum(obj.outdoor_temp),
      outdoor_humidity: toNum(obj.outdoor_humidity),
      apparent_temp: toNum(obj.apparent_temp),
      rain_mm: toNum(obj.rain_mm, 0),
      cloud_cover: toNum(obj.cloud_cover, 0),
      wind_speed: toNum(obj.wind_speed, 0),
      wind_direction: toNum(obj.wind_direction, -1),
      weather_code: toNum(obj.weather_code, 0),
      indoor_temp: toNum(obj.indoor_temp),
      indoor_humidity: toNum(obj.indoor_humidity),
      pressure_hpa: toNum(obj.pressure_hpa),
      battery_pct: toNum(obj.battery_pct, 0),
      wifi_rssi: toNum(obj.wifi_rssi, -60),
      boot_count: toNum(obj.boot_count, 0),
      wake_button: obj.wake_button === 'true',
      data_ok: obj.data_ok !== 'false',
    });
  }
  return rows;
}

function splitCsvLine(line) {
  const out = [];
  let cur = '';
  let inQuotes = false;
  for (let i = 0; i < line.length; i++) {
    const ch = line[i];
    if (ch === '"') {
      if (inQuotes && line[i + 1] === '"') {
        cur += '"';
        i++;
      } else {
        inQuotes = !inQuotes;
      }
    } else if (ch === ',' && !inQuotes) {
      out.push(cur);
      cur = '';
    } else {
      cur += ch;
    }
  }
  out.push(cur);
  return out;
}

function toNum(v, fallback = 0) {
  const n = Number(v);
  return Number.isFinite(n) ? n : fallback;
}

function escapeFluxString(s) {
  return String(s).replace(/\\/g, '\\\\').replace(/"/g, '\\"');
}

function escapeTag(s) {
  return String(s).replace(/\\/g, '\\\\').replace(/ /g, '\\ ').replace(/,/g, '\\,').replace(/=/g, '\\=');
}
