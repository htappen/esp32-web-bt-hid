import http from 'node:http';
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const webDir = path.resolve(__dirname, '../web');
const port = Number(process.env.PORT || 8080);

const state = {
  wifiMode: 'STA',
  ssid: 'MockHomeWiFi',
  ip: `127.0.0.1:${port}`,
  rssi: -52,
  mdns: 'esp32-hid.local',
  bleState: 'Connected',
  bleName: 'ESP32-HID',
  bonded: true,
  bondedAddr: 'AA:BB:CC:DD:EE:FF',
  fwVersion: 'dev-mock',
  freeHeap: 245760,
  startMs: Date.now(),
  scanPoll: 0,
};

let activeWs = null;

function wsEncode(opcode, data) {
  const payload = Buffer.isBuffer(data) ? data : Buffer.from(data);
  const len = payload.length;
  const hdr = len < 126
    ? Buffer.from([0x80 | opcode, len])
    : Buffer.from([0x80 | opcode, 126, (len >> 8) & 0xff, len & 0xff]);
  return Buffer.concat([hdr, payload]);
}

function wsSendText(sock, obj) {
  if (sock && !sock.destroyed) sock.write(wsEncode(0x1, JSON.stringify(obj)));
}

function i8(b) {
  return b > 127 ? b - 256 : b;
}

function logHidFrame(buf) {
  if (!buf.length) return;
  const op = buf[0];
  switch (op) {
    case 1:
      console.log(`[WS] KEY_DOWN   code=0x${(buf[1] || 0).toString(16).padStart(2, '0')} mods=0x${(buf[2] || 0).toString(16).padStart(2, '0')}`);
      break;
    case 2:
      console.log(`[WS] KEY_UP     code=0x${(buf[1] || 0).toString(16).padStart(2, '0')} mods=0x${(buf[2] || 0).toString(16).padStart(2, '0')}`);
      break;
    case 3:
      console.log(`[WS] MOUSE_MOVE dx=${i8(buf[1] || 0)} dy=${i8(buf[2] || 0)} wheel=${i8(buf[3] || 0)}`);
      break;
    case 4:
      console.log(`[WS] MOUSE_BTNS mask=0x${(buf[1] || 0).toString(16).padStart(2, '0')}`);
      break;
    case 5:
      console.log('[WS] RELEASE_ALL');
      break;
    case 6:
      break; // keepalive ping
    default:
      console.log(`[WS] UNKNOWN op=0x${op.toString(16)} len=${buf.length}`);
  }
}

function currentStatus() {
  return {
    wifiMode: state.wifiMode,
    ssid: state.ssid,
    ip: state.ip,
    rssi: state.rssi,
    mdns: state.mdns,
    bleState: state.bleState,
    bleName: state.bleName,
    bonded: state.bonded,
    bondedAddr: state.bondedAddr,
    fwVersion: state.fwVersion,
    freeHeap: state.freeHeap,
    uptimeSec: Math.floor((Date.now() - state.startMs) / 1000),
  };
}

function readBody(req) {
  return new Promise((resolve) => {
    const chunks = [];
    req.on('data', (c) => chunks.push(c));
    req.on('end', () => resolve(Buffer.concat(chunks)));
  });
}

function json(res, code, obj) {
  const body = JSON.stringify(obj);
  res.writeHead(code, { 'Content-Type': 'application/json', 'Cache-Control': 'no-cache' });
  res.end(body);
}

function serveFile(res, file, contentType) {
  fs.readFile(path.join(webDir, file), (err, data) => {
    if (err) {
      res.writeHead(404);
      res.end('Not found');
      return;
    }
    res.writeHead(200, { 'Content-Type': contentType, 'Cache-Control': 'no-cache' });
    res.end(data);
  });
}

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url || '/', `http://localhost:${port}`);
  if (req.method === 'GET' && url.pathname === '/') return serveFile(res, 'index.html', 'text/html; charset=utf-8');
  if (req.method === 'GET' && url.pathname === '/settings') return serveFile(res, 'settings.html', 'text/html; charset=utf-8');
  if (req.method === 'GET' && url.pathname === '/hid_protocol.js') return serveFile(res, 'hid_protocol.js', 'application/javascript; charset=utf-8');
  if (req.method === 'GET' && url.pathname === '/favicon.ico') { res.writeHead(204); return res.end(); }

  if (req.method === 'GET' && url.pathname === '/api/status') return json(res, 200, currentStatus());

  if (req.method === 'POST' && url.pathname === '/api/wifi/scan') {
    state.scanPoll = 1;
    return json(res, 200, { scanning: true, networks: [] });
  }

  if (req.method === 'GET' && url.pathname === '/api/wifi/scan') {
    state.scanPoll = 0;
    return json(res, 200, {
      scanning: false,
      networks: [
        { ssid: 'MockHomeWiFi', rssi: -48, secure: true },
        { ssid: 'Guest_2.4G', rssi: -67, secure: false },
        { ssid: 'NeighborNet', rssi: -81, secure: true },
      ],
    });
  }

  if (req.method === 'POST' && url.pathname === '/api/wifi/save') {
    const body = JSON.parse((await readBody(req)).toString('utf8') || '{}');
    if (!body.ssid) return json(res, 400, { error: 'SSID required' });
    state.ssid = body.ssid;
    state.wifiMode = 'STA';
    console.log(`[API] Wi-Fi saved: ssid=${body.ssid}`);
    return json(res, 200, { ok: true });
  }

  if (req.method === 'POST' && url.pathname === '/api/wifi/forget') {
    state.ssid = 'ESP32-HID-MOCK';
    state.wifiMode = 'AP';
    console.log('[API] Wi-Fi forgotten');
    return json(res, 200, { ok: true });
  }

  if (req.method === 'POST' && url.pathname === '/api/ble/name') {
    const body = JSON.parse((await readBody(req)).toString('utf8') || '{}');
    if (!body.name || body.name.length > 24) return json(res, 400, { error: 'Invalid BLE name' });
    state.bleName = body.name;
    console.log(`[API] BLE name set: ${body.name}`);
    return json(res, 200, { ok: true });
  }

  if (req.method === 'POST' && url.pathname === '/api/ble/advertise') {
    state.bleState = 'Advertising';
    console.log('[API] BLE re-advertise');
    return json(res, 200, { ok: true });
  }

  if (req.method === 'POST' && url.pathname === '/api/ble/forget') {
    state.bonded = false;
    state.bondedAddr = '';
    state.bleState = 'Advertising';
    console.log('[API] BLE bond forgotten');
    return json(res, 200, { ok: true });
  }

  if (req.method === 'POST' && url.pathname === '/api/ota') {
    const data = await readBody(req);
    console.log(`[API] Mock OTA received ${data.length} bytes`);
    if (data.length < 36 || data[0] !== 0xe9) {
      return json(res, 400, { error: 'Invalid ESP32-S3 firmware.bin header' });
    }
    return json(res, 200, { ok: true, bytes: data.length });
  }

  if (req.method === 'POST' && (url.pathname === '/api/system/reboot' || url.pathname === '/api/system/factory-reset')) {
    console.log(`[API] ${url.pathname}`);
    return json(res, 200, { ok: true });
  }

  json(res, 404, { error: 'Not found' });
});

server.on('upgrade', (req, socket) => {
  if (req.url !== '/ws') {
    socket.destroy();
    return;
  }
  const key = req.headers['sec-websocket-key'];
  if (!key) {
    socket.destroy();
    return;
  }
  const accept = crypto.createHash('sha1')
    .update(key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11')
    .digest('base64');

  socket.write(
    'HTTP/1.1 101 Switching Protocols\r\n'
    + 'Upgrade: websocket\r\n'
    + 'Connection: Upgrade\r\n'
    + `Sec-WebSocket-Accept: ${accept}\r\n\r\n`,
  );

  if (activeWs && activeWs !== socket && !activeWs.destroyed) {
    wsSendText(activeWs, { type: 'taken_over' });
    activeWs.end(wsEncode(0x8, Buffer.alloc(0)));
  }
  activeWs = socket;
  console.log('[WS] Client connected');
  wsSendText(socket, { type: 'status', ...currentStatus() });

  let buf = Buffer.alloc(0);
  socket.on('data', (chunk) => {
    buf = Buffer.concat([buf, chunk]);
    while (buf.length >= 2) {
      const b0 = buf[0];
      const b1 = buf[1];
      const opcode = b0 & 0x0f;
      const masked = (b1 & 0x80) !== 0;
      let len = b1 & 0x7f;
      let off = 2;
      if (len === 126) {
        if (buf.length < 4) break;
        len = buf.readUInt16BE(2);
        off = 4;
      } else if (len === 127) {
        if (buf.length < 10) break;
        len = Number(buf.readBigUInt64BE(2));
        off = 10;
      }
      const need = off + (masked ? 4 : 0) + len;
      if (buf.length < need) break;

      const payload = Buffer.allocUnsafe(len);
      if (masked) {
        const mask = buf.subarray(off, off + 4);
        const raw = buf.subarray(off + 4, need);
        for (let i = 0; i < len; i++) payload[i] = raw[i] ^ mask[i & 3];
      } else {
        buf.copy(payload, 0, off, need);
      }
      buf = buf.subarray(need);

      if (opcode === 0x8) {
        socket.end(wsEncode(0x8, Buffer.alloc(0)));
        return;
      }
      if (opcode === 0x9) {
        socket.write(wsEncode(0xa, payload));
        continue;
      }
      if (opcode === 0x2) {
        logHidFrame(payload);
      }
    }
  });

  socket.on('close', () => {
    if (activeWs === socket) {
      activeWs = null;
      console.log('[WS] Active client disconnected');
    }
  });
});

server.listen(port, '127.0.0.1', () => {
  console.log(`Mock ESP32 HID server listening on http://127.0.0.1:${port}`);
});
