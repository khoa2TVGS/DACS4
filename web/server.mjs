import { createServer } from 'node:http';
import { existsSync, readFileSync, statSync } from 'node:fs';
import { dirname, extname, join, resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { analyzeTelemetry, readingsToCsv, wmoDescription, windCompass } from './lib/analytics.mjs';
import { createInfluxClient } from './lib/influx.mjs';
import { createStore, DEFAULT_DEVICE_ID, validateTelemetryPayload } from './lib/store.mjs';

const __dirname = dirname(fileURLToPath(import.meta.url));
const PUBLIC_DIR = join(__dirname, 'public');

const MIME_TYPES = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.webmanifest': 'application/manifest+json; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
};

const RANGE_HOURS = { '6h': 6, '24h': 24, '7d': 168 };

export function loadDotEnv(envPath = join(__dirname, '.env')) {
  if (!existsSync(envPath)) return;
  for (const raw of readFileSync(envPath, 'utf8').split(/\r?\n/)) {
    const line = raw.trim();
    if (!line || line.startsWith('#')) continue;
    const eq = line.indexOf('=');
    if (eq <= 0) continue;
    const key = line.slice(0, eq).trim();
    const val = line.slice(eq + 1).trim().replace(/^['"]|['"]$/g, '');
    if (!(key in process.env)) process.env[key] = val;
  }
}

export function createAppServer({ store = createStore(), influx = createInfluxClient() } = {}) {
  return createServer(async (req, res) => {
    try {
      const url = new URL(req.url || '/', `http://${req.headers.host || 'localhost'}`);
      const path = url.pathname;

      if (path.startsWith('/api/')) {
        await handleApi(req, res, url, store, influx);
        return;
      }

      serveStatic(res, path);
    } catch (err) {
      sendJson(res, 500, { error: err.message || 'Internal server error' });
    }
  });
}

async function handleApi(req, res, url, store, influx) {
  const path = url.pathname;

  // Health probe
  if (req.method === 'GET' && path === '/api/health') {
    sendJson(res, 200, { ok: true, influx_configured: influx.configured });
    return;
  }

  // Main dashboard snapshot
  if (req.method === 'GET' && path === '/api/dashboard') {
    const deviceId = sanitizeDeviceId(url.searchParams.get('device'));
    const rangeKey = RANGE_HOURS[url.searchParams.get('range')] ? url.searchParams.get('range') : '24h';
    const config = store.getConfig(deviceId);
    const { history, source, influxError } = await resolveHistory(deviceId, rangeKey, store, influx);
    const latest = history[history.length - 1] ?? null;
    const analytics = analyzeTelemetry(history, config);

    sendJson(res, 200, {
      device: deviceId,
      range: rangeKey,
      source,
      influx_configured: influx.configured,
      influx_error: influxError,
      config,
      latest: latest
        ? { ...latest, weather_text: wmoDescription(latest.weather_code), wind_compass: windCompass(latest.wind_direction) }
        : null,
      history,
      analytics,
    });
    return;
  }

  // CSV export
  if (req.method === 'GET' && path === '/api/export.csv') {
    const deviceId = sanitizeDeviceId(url.searchParams.get('device'));
    const rangeKey = RANGE_HOURS[url.searchParams.get('range')] ? url.searchParams.get('range') : '24h';
    const { history } = await resolveHistory(deviceId, rangeKey, store, influx);
    const csv = readingsToCsv(history);
    res.writeHead(200, {
      'Content-Type': 'text/csv; charset=utf-8',
      'Content-Disposition': `attachment; filename="${deviceId}-${rangeKey}.csv"`,
      'Cache-Control': 'no-store',
    });
    res.end(csv);
    return;
  }

  // Pull-on-wake config endpoint (ready for ESP-IDF esp_http_client)
  const configMatch = path.match(/^\/api\/device\/([a-zA-Z0-9_-]{1,40})\/config$/);
  if (configMatch) {
    const deviceId = configMatch[1];
    if (req.method === 'GET') {
      const cfg = store.getConfig(deviceId);
      sendJson(res, 200, cfg);
      return;
    }
    if (req.method === 'PUT') {
      const body = await readJsonBody(req);
      if (!body.ok) {
        sendJson(res, 400, { error: body.error });
        return;
      }
      const result = store.updateConfig(deviceId, body.data);
      if (!result.ok) {
        sendJson(res, 422, { error: 'Validation failed', errors: result.errors });
        return;
      }
      sendJson(res, 200, result.config);
      return;
    }
  }

  // Telemetry ingest (usable by future ESP-IDF firmware and web simulator)
  // shortcut: unauthenticated device endpoints for local LAN/dev, upgrade with bearer device token before public exposure
  const telemetryMatch = path.match(/^\/api\/device\/([a-zA-Z0-9_-]{1,40})\/telemetry$/);
  if (telemetryMatch && req.method === 'POST') {
    const deviceId = telemetryMatch[1];
    const body = await readJsonBody(req);
    if (!body.ok) {
      sendJson(res, 400, { error: body.error });
      return;
    }
    const cfg = store.getConfig(deviceId);
    const validated = validateTelemetryPayload(body.data, deviceId, cfg.location);
    if (!validated.ok) {
      sendJson(res, 422, { error: validated.error });
      return;
    }
    const saved = store.appendReading(deviceId, validated.reading);
    let influxWritten = false;
    if (influx.configured) {
      try {
        influxWritten = await influx.writeReading(saved);
      } catch {
        influxWritten = false;
      }
    }
    sendJson(res, 201, { reading: saved, influx_written: influxWritten });
    return;
  }

  sendJson(res, 404, { error: 'Not found' });
}

async function resolveHistory(deviceId, rangeKey, store, influx) {
  if (influx.configured) {
    try {
      const remote = await influx.queryHistory(deviceId, rangeKey);
      if (remote && remote.length > 0) {
        return { history: remote, source: 'influxdb', influxError: null };
      }
      return {
        history: store.getHistory(deviceId, RANGE_HOURS[rangeKey]),
        source: 'local',
        influxError: 'InfluxDB returned 0 rows for this range; showing local readings.',
      };
    } catch (err) {
      return {
        history: store.getHistory(deviceId, RANGE_HOURS[rangeKey]),
        source: 'local',
        influxError: err.message,
      };
    }
  }
  return {
    history: store.getHistory(deviceId, RANGE_HOURS[rangeKey]),
    source: 'local',
    influxError: null,
  };
}

function serveStatic(res, reqPath) {
  const rel = reqPath === '/' ? 'index.html' : reqPath.replace(/^\/+/, '');
  const fullPath = resolve(PUBLIC_DIR, rel);
  if (
    (fullPath !== PUBLIC_DIR && !fullPath.startsWith(PUBLIC_DIR + sep)) ||
    !existsSync(fullPath) ||
    !statSync(fullPath).isFile()
  ) {
    res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' });
    res.end('Not found');
    return;
  }
  const ext = extname(fullPath);
  res.writeHead(200, {
    'Content-Type': MIME_TYPES[ext] || 'application/octet-stream',
    'Cache-Control': ext === '.html' ? 'no-cache' : 'public, max-age=300',
  });
  res.end(readFileSync(fullPath));
}

function sendJson(res, status, payload) {
  res.writeHead(status, {
    'Content-Type': 'application/json; charset=utf-8',
    'Cache-Control': 'no-store',
  });
  res.end(JSON.stringify(payload));
}

function sanitizeDeviceId(raw) {
  if (!raw) return DEFAULT_DEVICE_ID;
  return /^[a-zA-Z0-9_-]{1,40}$/.test(raw) ? raw : DEFAULT_DEVICE_ID;
}

async function readJsonBody(req) {
  const chunks = [];
  let total = 0;
  for await (const chunk of req) {
    total += chunk.length;
    if (total > 64 * 1024) return { ok: false, error: 'Payload too large' };
    chunks.push(chunk);
  }
  try {
    const data = JSON.parse(Buffer.concat(chunks).toString('utf8'));
    if (!data || typeof data !== 'object' || Array.isArray(data)) {
      return { ok: false, error: 'Expected JSON object' };
    }
    return { ok: true, data };
  } catch {
    return { ok: false, error: 'Invalid JSON body' };
  }
}

const isMain = process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url);
if (isMain) {
  loadDotEnv();
  const port = Number(process.env.PORT || 3000);
  const host = process.env.HOST || '0.0.0.0';
  const server = createAppServer();
  server.listen(port, host, () => {
    console.log(`Weather Station Web running at http://${host}:${port}`);
  });
}
