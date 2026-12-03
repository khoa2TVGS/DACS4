import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import {
  analyzeTelemetry,
  calcDewPoint,
  calcHeatIndex,
  calcPressureTrend,
  projectNextHourTemp,
  readingsToCsv,
} from './lib/analytics.mjs';
import { parseInfluxPivotCsv } from './lib/influx.mjs';
import { createStore, defaultConfig } from './lib/store.mjs';
import { createAppServer } from './server.mjs';

test('analytics computes dew point, heat index, pressure drop alert, and 1h projection', () => {
  assert.equal(calcDewPoint(30, 70), 23.9);
  assert.ok(calcHeatIndex(32, 70) > 38);
  assert.equal(calcHeatIndex(22, 50), 22);

  const now = Date.now();
  const history = [
    { timestamp: new Date(now - 3 * 3600000).toISOString(), indoor_temp: 30.0, outdoor_temp: 28.0, indoor_humidity: 70, pressure_hpa: 1008.0, rain_mm: 0, battery_pct: 50 },
    { timestamp: new Date(now - 2 * 3600000).toISOString(), indoor_temp: 31.0, outdoor_temp: 28.5, indoor_humidity: 74, pressure_hpa: 1006.5, rain_mm: 0.2, battery_pct: 40 },
    { timestamp: new Date(now - 1 * 3600000).toISOString(), indoor_temp: 32.0, outdoor_temp: 29.0, indoor_humidity: 78, pressure_hpa: 1005.0, rain_mm: 0.4, battery_pct: 25 },
    { timestamp: new Date(now).toISOString(), indoor_temp: 33.0, outdoor_temp: 29.5, indoor_humidity: 80, pressure_hpa: 1004.5, rain_mm: 0.6, battery_pct: 12 },
  ];

  const trend = calcPressureTrend(history);
  assert.equal(trend.delta3h, -3.5);
  assert.equal(trend.direction, 'falling fast');

  const nextTemp = projectNextHourTemp(history);
  assert.equal(nextTemp, 34.0);

  const report = analyzeTelemetry(history, defaultConfig());
  const metrics = report.alerts.map((a) => a.metric);
  assert.ok(metrics.includes('Indoor temperature'));
  assert.ok(metrics.includes('Indoor humidity'));
  assert.ok(metrics.includes('Battery'));
  assert.ok(metrics.includes('Barometer'));
  assert.ok(metrics.includes('Sensor thermal bias'));

  const csv = readingsToCsv(history);
  assert.ok(csv.startsWith('timestamp,device,location,'));
  assert.equal(csv.trim().split('\n').length, 5);
});

test('parseInfluxPivotCsv parses pivoted Flux CSV output', () => {
  const sample = [
    '#group,false,false,true,true,false,false,false',
    ',result,table,_time,device,location,indoor_temp,outdoor_temp,pressure_hpa,battery_pct,wake_button,data_ok',
    ',_result,0,2026-06-28T08:51:59Z,weather_station_01,da_nang,32.7,30.0,1003.2,85,false,true',
  ].join('\n');

  const rows = parseInfluxPivotCsv(sample);
  assert.equal(rows.length, 1);
  assert.equal(rows[0].indoor_temp, 32.7);
  assert.equal(rows[0].outdoor_temp, 30.0);
  assert.equal(rows[0].pressure_hpa, 1003.2);
  assert.equal(rows[0].battery_pct, 85);
  assert.equal(rows[0].wake_button, false);
  assert.equal(rows[0].data_ok, true);
});

test('HTTP API supports dashboard, pull-on-wake config, telemetry ingest, CSV export, and boundary checks', async () => {
  const dir = mkdtempSync(join(tmpdir(), 'dacs4-web-test-'));
  const store = createStore(join(dir, 'state.json'));
  const fakeInflux = { configured: false, queryHistory: async () => null, writeReading: async () => false };
  const server = createAppServer({ store, influx: fakeInflux });

  await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
  const { port } = server.address();
  const base = `http://127.0.0.1:${port}`;

  try {
    const health = await fetch(`${base}/api/health`).then((r) => r.json());
    assert.equal(health.ok, true);

    const dash = await fetch(`${base}/api/dashboard?range=24h`).then((r) => r.json());
    assert.equal(dash.source, 'local');
    assert.ok(dash.history.length > 0);
    assert.equal(dash.config.city, 'Da Nang');

    // Valid config update increments version for ESP-IDF pull-on-wake sync
    const putOk = await fetch(`${base}/api/device/weather_station_01/config`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ city: 'Hoi An', lat: 15.8801, lon: 108.338, sleep_min: 10, eink_note: 'Carry rain jacket' }),
    });
    assert.equal(putOk.status, 200);
    const updated = await putOk.json();
    assert.equal(updated.version, 2);
    assert.equal(updated.city, 'Hoi An');
    assert.equal(updated.sleep_min, 10);

    // Invalid config rejected at trust boundary
    const putBad = await fetch(`${base}/api/device/weather_station_01/config`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ lat: 120, sleep_min: 0 }),
    });
    assert.equal(putBad.status, 422);

    // Telemetry ingest
    const postOk = await fetch(`${base}/api/device/weather_station_01/telemetry`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({
        indoor_temp: 29.4,
        indoor_humidity: 64,
        pressure_hpa: 1009.5,
        outdoor_temp: 27.8,
        battery_pct: 91,
        boot_count: 99,
        wake_button: true,
      }),
    });
    assert.equal(postOk.status, 201);
    const posted = await postOk.json();
    assert.equal(posted.reading.indoor_temp, 29.4);
    assert.equal(posted.reading.boot_count, 99);

    // Invalid telemetry rejected
    const postBad = await fetch(`${base}/api/device/weather_station_01/telemetry`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ indoor_temp: 999, indoor_humidity: 50, pressure_hpa: 1000 }),
    });
    assert.equal(postBad.status, 422);

    // CSV export
    const csvRes = await fetch(`${base}/api/export.csv?range=24h`);
    assert.equal(csvRes.status, 200);
    const csvText = await csvRes.text();
    assert.ok(csvText.includes('29.4'));

    // Static traversal rejected
    const trav = await fetch(`${base}/../server.mjs`);
    assert.equal(trav.status, 404);
  } finally {
    server.close();
    rmSync(dir, { recursive: true, force: true });
  }
});
