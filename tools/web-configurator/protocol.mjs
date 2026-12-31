import {sha256} from './sha256.mjs';
const encoder = new TextEncoder();
const decoder = new TextDecoder('utf-8', { fatal: true });
export const CMD = Object.freeze({ HELLO: 1, INFO: 2, CAMERA: 3, PAIR: 4, BEGIN: 5, DATA: 6, END: 7, ABORT: 8, REBOOT: 9, EXIT: 10, SETTINGS: 11, TELEMETRY: 12, OSD_LAYOUT: 13, SET_OSD_LAYOUT: 14, WIFI_INFO: 15, WIFI_ENTER: 16, RUN: 17, RESET: 18,
  SCAN: 19, NEARBY: 20, CHOOSE: 21, CANCEL_SCAN: 22, DJI_WAKE: 23, DIAGNOSTICS: 24, UART_DIRECTION: 25,
  OTA_BAUD: 26, OTA_PROBE: 27, Z_BEGIN: 28, Z_DATA: 29, Z_LAST: 30, TEST_RECORDING: 31 });
const NORMAL_BAUD = 115200, OTA_BAUD = 921600, BLOCK_SIZE = 16384;
export const BOARDS = Object.freeze({ rotorrec_esp32c3: 5, rotorrec_c3_mini_r1: 5, rotorrec_c3_mini_r4: 5, rotorrec_esp32c6: 13 });
export const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
const view = bytes => new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
export const u32 = number => { const bytes = new Uint8Array(4); view(bytes).setUint32(0, number, true); return bytes; };
const join = (a, b) => { const bytes = new Uint8Array(a.length + b.length); bytes.set(a); bytes.set(b, a.length); return bytes; };
const crcTable = Uint32Array.from({ length: 256 }, (_, n) => {
  for (let bit = 0; bit < 8; bit++) n = (n >>> 1) ^ ((n & 1) ? 0xedb88320 : 0);
  return n;
});
export function crc32(bytes) {
  let crc = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) crc = (crc >>> 8) ^ crcTable[(crc ^ bytes[i]) & 255];
  return (crc ^ 0xffffffff) >>> 0;
}
const magic = encoder.encode('RREC');
const empty = new Uint8Array();
export function encode(command, session, sequence, payload = new Uint8Array()) {
  if (payload.length > 1040) throw new Error('Packet too large.');
  const bytes = new Uint8Array(20 + payload.length), data = view(bytes);
  bytes.set(magic); bytes[4] = 1; bytes[5] = command;
  data.setUint32(6, session, true); data.setUint32(10, sequence, true); data.setUint16(14, payload.length, true);
  bytes.set(payload, 16); data.setUint32(bytes.length - 4, crc32(bytes.subarray(0, -4)), true);
  return bytes;
}
export class Parser {
  buffer = empty;
  #scratch;
  feed(bytes) {
    const packets = [];
    if (!bytes.length) return packets;
    let b = bytes instanceof Uint8Array ? bytes : Uint8Array.from(bytes);
    if (this.buffer.length) {
      const size = this.buffer.length + b.length;
      if (size <= this.#scratch.length) {
        this.#scratch.set(b, this.buffer.length);
        b = this.#scratch.subarray(0, size);
      } else {
        b = join(this.buffer, b);
      }
    }
    const data = view(b);
    let i = 0;
    while ((i = b.indexOf(magic[0], i)) !== -1) {
      const remaining = b.length - i;
      let prefix = 1;
      while (prefix < 4 && prefix < remaining && b[i + prefix] === magic[prefix]) prefix++;
      if (prefix < Math.min(4, remaining)) { i++; continue; }
      if (remaining < 16) break;
      const length = data.getUint16(i + 14, true), size = length + 20;
      if (b[i + 4] !== 1 || length > 1040) { i++; continue; }
      if (remaining < size) break;
      const end = i + size - 4;
      if (crc32(b.subarray(i, end)) !== data.getUint32(end, true)) { i++; continue; }
      packets.push({ command: b[i + 5], session: data.getUint32(i + 6, true), sequence: data.getUint32(i + 10, true),
        payload: new Uint8Array(b.subarray(i + 16, end)) });
      i += size;
    }
    // Only a partial frame needs storage beyond this read.
    this.buffer = empty;
    if (i >= 0) {
      this.#scratch ??= new Uint8Array(1060);
      if (i || b.buffer !== this.#scratch.buffer) this.#scratch.set(b.subarray(i));
      this.buffer = this.#scratch.subarray(0, b.length - i);
    }
    return packets;
  }
}
export function encodeSettings(s) {
  const { hilight_user: tag = 0, gopro_auto_wake: wake = true, action2_auto_video: autoVideo = false } = s;
  if (typeof wake !== 'boolean') throw new Error('Invalid GoPro auto-wake setting.');
  if (typeof autoVideo !== 'boolean') throw new Error('Invalid Action 2 auto video setting.');
  if (!Number.isInteger(tag) || tag < 0 || tag > 4 || tag + 39 === s.user_mode_id)
    throw new Error('Assign GoPro HiLight to a different USER mode than the recording switch or turn it off.');
  if (!['user_mode_id', 'osd_lines', 'led_percent', 'low_battery_percent'].every(k => Number.isInteger(s[k])) ||
      typeof s.link_paused !== 'boolean' || typeof s.owns_extra_lines !== 'boolean' ||
      s.user_mode_id < 40 || s.user_mode_id > 43 || ![2, 4].includes(s.osd_lines) ||
      s.led_percent < 1 || s.led_percent > 100 || s.low_battery_percent < 0 || s.low_battery_percent > 100 ||
      (s.osd_lines === 4 && !s.owns_extra_lines)) throw new Error('Invalid settings.');
  return (0x01000000 | (wake ? 0 : 1 << 23) | (tag << 20) | (autoVideo ? 1 << 19 : 0) |
    (s.user_mode_id - 40) | (s.osd_lines === 4 ? 4 : 0) | (s.link_paused ? 8 : 0) |
    (s.led_percent << 4) | (s.low_battery_percent << 11) | (s.owns_extra_lines ? 1 << 18 : 0)) >>> 0;
}
export function decodeSettings(raw) {
  if (!Number.isInteger(raw) || raw < 0 || raw > 0xffffffff || (raw >>> 24) !== 1) throw new Error('Unsupported settings format.');
  const s = { gopro_auto_wake: !(raw & (1 << 23)), hilight_user: (raw >>> 20) & 7, action2_auto_video: !!(raw & (1 << 19)),
    user_mode_id: 40 + (raw & 3), osd_lines: raw & 4 ? 4 : 2, link_paused: !!(raw & 8),
    led_percent: (raw >>> 4) & 127, low_battery_percent: (raw >>> 11) & 127, owns_extra_lines: !!(raw & (1 << 18)) };
  encodeSettings(s); return s;
}
export function encodeControl(s) {
  if (!['record_mode', 'stop_delay_seconds', 'low_remaining_seconds'].every(k => Number.isInteger(s[k])) ||
      s.record_mode < 0 || s.record_mode > 4 || s.stop_delay_seconds < 0 || s.stop_delay_seconds > 30 ||
      s.low_remaining_seconds < 0 || s.low_remaining_seconds > 3600 ||
      !['auto_record', 'auto_stop', 'heads_up_warnings'].every(k => typeof s[k] === 'boolean'))
    throw new Error('Invalid recording mode, stop delay or remaining time threshold.');
  return (0x01000000 | s.record_mode | (s.stop_delay_seconds << 3) | (s.auto_record ? 1 << 8 : 0) |
    (s.auto_stop ? 1 << 9 : 0) | (s.low_remaining_seconds << 10) | (s.heads_up_warnings ? 1 << 22 : 0)) >>> 0;
}
export function decodeControl(raw) {
  if (!Number.isInteger(raw) || raw < 0 || raw > 0xffffffff || (raw & 0xff800000) !== 0x01000000)
    throw new Error('Unsupported recording settings format.');
  const s = { record_mode: raw & 7, stop_delay_seconds: (raw >>> 3) & 31, auto_record: !!(raw & (1 << 8)),
    auto_stop: !!(raw & (1 << 9)), low_remaining_seconds: (raw >>> 10) & 4095, heads_up_warnings: !!(raw & (1 << 22)) };
  encodeControl(s); return s;
}
export const savedSettings = info => ({
  ...decodeSettings(info.saved_settings_raw ?? info.settings_raw),
  ...(info.tx === undefined ? {} : {tx: info.saved_tx ?? info.tx})
});
export const savedControl = info => decodeControl(info.saved_control_raw ?? info.control_raw);
const validDirection = n => [0, 1, 2].includes(n);
export const supportsDirection = d => validDirection(d?.uart_direction) && validDirection(d?.saved_uart_direction);
export function hasWakePeer({wake_peer: peer, profile_save_error}) {
  return typeof peer === 'string' && /^[0-9A-F]{12}0[01]$/.test(peer) &&
    !/^(0{12}|F{12})/.test(peer) && !profile_save_error;
}
export const hex = bytes => [...bytes].map(v => v.toString(16).padStart(2, '0')).join('');
const layoutTokens = new Set(['state', 'battery', 'elapsed', 'remaining', 'format', 'space', 'mode', 'preset', 'tags', 'eis']);
export const action2Tokens = Object.freeze(['voltage', 'bat_temp', 'current', 'total']);
export function encodeLayout(rows, action2 = true) {
  if (!Array.isArray(rows) || rows.length !== 4) throw new Error('Provide four OSD lines.');
  const result = new Uint8Array(257); result[0] = 1;
  rows.forEach((row, index) => {
    if (typeof row !== 'string' || row.length > 63 || /[^\x20-\x7e]/.test(row)) throw new Error('Use up to 63 printable ASCII characters per line. The OSD shows the first 16 characters after expansion.');
    let tokens = 0;
    const literal = row.replace(/\{([a-z_]+)\}/g, (token, name) => {
      if (action2Tokens.includes(name)) {
        if (!action2) throw new Error(`Update the firmware to use the OSD field ${token}.`);
      } else if (!layoutTokens.has(name)) return token;
      tokens++; return '';
    });
    if (/[{}]/.test(literal) || tokens > 8) throw new Error('Use valid OSD field names and no more than eight fields per line.');
    result.set(encoder.encode(row), 1 + index * 64);
  });
  return result;
}
export function decodeLayout(bytes) {
  if (bytes.length !== 257 || bytes[0] !== 1) throw new Error('Invalid OSD layout version.');
  const rows = Array.from({length: 4}, (_, i) => {
    const row = bytes.subarray(1 + i * 64, 65 + i * 64), end = row.indexOf(0);
    if (end < 0) throw new Error('Missing OSD text terminator.');
    return decoder.decode(row.subarray(0, end));
  });
  encodeLayout(rows); return rows;
}
export async function imageMetadata(image) {
  if (image.length < 288 || image.length > 0x3f0000 || image[0] !== 0xe9 || view(image).getUint32(32, true) !== 0xabcd5432) throw new Error('Use a QuadREC app image. Combined factory images are unsupported.');
  const field = offset => { const bytes = image.subarray(offset, offset + 32), end = bytes.indexOf(0); if (end < 0 || bytes.subarray(0, end).some(b => b > 127)) throw new Error('Invalid firmware image description.'); return decoder.decode(bytes.subarray(0, end)); };
  const board = field(80), version = field(48);
  if (!Object.hasOwn(BOARDS, board) || !/^[A-Za-z0-9_.+\-]{1,31}$/.test(version) || view(image).getUint16(12, true) !== BOARDS[board]) throw new Error('Unsupported board or chip.');
  return { product: 'RotorREC', board, version, protocol: 1, layout: 1, size: image.length,
    sha256: hex(await sha256(image)), elf_sha256: hex(image.subarray(176, 208)) };
}
async function unzipEntry(compressed, method, length) {
  if (method === 0) { if (compressed.length !== length) throw new Error('Invalid ZIP entry length.'); return compressed; }
  if (method !== 8) throw new Error('Unsupported ZIP compression method.');
  if (typeof DecompressionStream !== 'function') throw new Error('This browser cannot decompress the ZIP. Use a recent version of Chrome or Edge to update firmware.');
  const reader = new Blob([compressed]).stream().pipeThrough(new DecompressionStream('deflate-raw')).getReader();
  const result = new Uint8Array(length); let offset = 0;
  try {
    while (true) { const { value, done } = await reader.read(); if (done) break;
      if (offset + value.length > length) throw new Error('ZIP entry exceeds its declared size.'); result.set(value, offset); offset += value.length; }
  } finally { await reader.cancel().catch(() => {}); reader.releaseLock(); }
  if (offset !== length) throw new Error('Incomplete ZIP contents.'); return result;
}
export async function loadPackage(bytes) {
  if (bytes.length < 22 || bytes.length > 0x410000) throw new Error('Invalid update package size.');
  const data = view(bytes); let end = bytes.length - 22;
  while (end >= Math.max(0, bytes.length - 65557) && !(data.getUint32(end, true) === 0x06054b50 && end + 22 + data.getUint16(end + 20, true) === bytes.length)) end--;
  if (end < Math.max(0, bytes.length - 65557) || data.getUint16(end + 4, true) || data.getUint16(end + 6, true) ||
      data.getUint16(end + 8, true) !== 2 || data.getUint16(end + 10, true) !== 2) throw new Error('The update package must contain only manifest.json and app.bin.');
  const start = data.getUint32(end + 16, true), size = data.getUint32(end + 12, true);
  if (start + size !== end) throw new Error('Invalid ZIP directory.');
  const files = {}; let cursor = start;
  for (let i = 0; i < 2; i++) {
    if (cursor + 46 > end || data.getUint32(cursor, true) !== 0x02014b50) throw new Error('Corrupt ZIP directory.');
    const flags = data.getUint16(cursor + 8, true), method = data.getUint16(cursor + 10, true), crc = data.getUint32(cursor + 16, true);
    const compressedSize = data.getUint32(cursor + 20, true), length = data.getUint32(cursor + 24, true), nameLength = data.getUint16(cursor + 28, true);
    const next = cursor + 46 + nameLength + data.getUint16(cursor + 30, true) + data.getUint16(cursor + 32, true);
    if (next > end || data.getUint16(cursor + 34, true) || (flags & ~0x808)) throw new Error('Unsupported ZIP format.');
    const name = decoder.decode(bytes.subarray(cursor + 46, cursor + 46 + nameLength)), local = data.getUint32(cursor + 42, true);
    if (!['app.bin', 'manifest.json'].includes(name) || Object.hasOwn(files, name) || length > (name === 'app.bin' ? 0x3f0000 : 4096)) throw new Error('Invalid ZIP entry name or size.');
    if (local + 30 > start || data.getUint32(local, true) !== 0x04034b50 || data.getUint16(local + 6, true) !== flags || data.getUint16(local + 8, true) !== method) throw new Error('Invalid ZIP local header.');
    const localNameLength = data.getUint16(local + 26, true), payloadStart = local + 30 + localNameLength + data.getUint16(local + 28, true);
    if (payloadStart + compressedSize > start || decoder.decode(bytes.subarray(local + 30, local + 30 + localNameLength)) !== name) throw new Error('Invalid ZIP file name or data range.');
    const content = await unzipEntry(bytes.subarray(payloadStart, payloadStart + compressedSize), method, length);
    if (crc32(content) !== crc) throw new Error('ZIP CRC check failed.'); files[name] = content; cursor = next;
  }
  if (cursor !== end) throw new Error('Incorrect ZIP directory length.');
  const metadata = JSON.parse(decoder.decode(files['manifest.json'])), actual = await imageMetadata(files['app.bin']);
  if (!metadata || Array.isArray(metadata) || Object.keys(metadata).length !== Object.keys(actual).length || Object.entries(actual).some(([k, v]) => metadata[k] !== v)) throw new Error('The manifest does not match the firmware.');
  return { metadata: actual, image: files['app.bin'] };
}
export function updateProblem({metadata, image}, current) {
  if (metadata.board !== current.board || metadata.layout !== current.layout || metadata.protocol !== current.protocol)
    return 'The package does not match the board, partition layout or protocol.';
  if (!Number.isInteger(current.capacity) || image.length > current.capacity)
    return 'The firmware exceeds the update partition capacity.';
  return '';
}
export class TimeoutError extends Error {}
export class DeviceError extends Error {}
// Probe at 0, 250, 500, 1000, 2000, 3000, 4000 and 5200 ms. The last
// probe coincides with the original first retry, then normal timeouts resume.
const bootProbeWindows = [250, 250, 500, 1000, 1000, 1000, 1200];
// Vary the probe spacing while the UART is detecting its direction. Leave
// several attempts after an abandoned management session expires at 30 s.
const ttlProbeWindows = [350, 550, 750, 1150];
const ttlConnectLimit = 35000;
async function packBlocks(image, cancelled) {
  if (typeof CompressionStream !== 'function') return null;
  const blocks = [];
  let size = 0;
  for (let i = 0; i < image.length; i += BLOCK_SIZE) {
    if (cancelled()) throw new Error('Update canceled.');
    const raw = image.subarray(i, i + BLOCK_SIZE);
    let bytes;
    try {
      const stream = new Blob([raw]).stream().pipeThrough(new CompressionStream('deflate'));
      bytes = new Uint8Array(await new Response(stream).arrayBuffer());
    } catch { return null; } // Unsupported browser. No device command has been sent.
    if (!bytes.length || bytes.length > BLOCK_SIZE + 128) return null;
    blocks.push({ bytes, length: raw.length });
    size += bytes.length;
  }
  return size < image.length ? blocks : null;
}

export class Client {
  constructor(port) { this.port = port; this.reset(); }
  reset() { this.session = crypto.getRandomValues(new Uint32Array(1))[0] || 1; this.sequence = 0; this.parser = new Parser(); this.uncertain = false; }
  async request(command, payload = new Uint8Array(), timeout = 5000, retries = 3) {
    if (this.uncertain) throw new Error('The previous command outcome is unknown. Disconnect, wait 30 seconds and reconnect.');
    const wire = encode(command, this.session, this.sequence, payload);
    let problem;
    for (let attempt = 0; attempt < retries; attempt++) {
      // HTTP completes the exchange in write(). Serial can deliver multiple
      // fragments after write() returns, so only that path needs a read loop.
      const started = performance.now();
      const response = await this.port.write(wire, timeout);
      const deadline = performance.now() + timeout;
      do {
        const bytes = response ? response.bytes : await this.port.read(Math.max(1, deadline - performance.now()));
        if (!bytes) break;
        for (const packet of this.parser.feed(bytes)) {
          if (packet.command !== (command | 0x80) || packet.session !== this.session || packet.sequence !== this.sequence) continue;
          if (packet.payload.length < 4) {
            if (response) break;
            throw new Error('Incomplete device response.');
          }
          this.sequence++;
          const error = view(packet.payload).getUint32(0, true);
          if (error) throw Object.assign(new DeviceError(`The device rejected command ${command} (0x${error.toString(16)}). Check the device status and make sure the camera is idle.`), { code: error });
          return packet.payload.slice(4);
        }
      } while (!response && performance.now() < deadline);
      this.parser = new Parser();
      if (response) {
        problem = response.error || 'Incomplete or mismatched Wi-Fi response.';
        if (command !== CMD.HELLO) problem += ' The last operation is unconfirmed. Check the device after reconnecting.';
        if (response.retry === false) {
          if (command === CMD.END && attempt > 0) break; // A prior END may have committed.
          this.uncertain = true;
          throw new Error(problem);
        }
        // A session conflict ends this request immediately. Boot verification
        // can still use its own timeout handler to start a fresh session.
        const bootProbe = command === CMD.HELLO && retries === 1;
        if (response.conflict && !bootProbe) break;
        // Pace fast failures, but do not extend an expired fetch timeout.
        const spacing = bootProbe ? Math.min(timeout, 1000) : 200 * (attempt + 1);
        const delay = spacing - (performance.now() - started);
        if ((bootProbe || attempt + 1 < retries) && delay > 0) await sleep(delay);
      }
    }
    this.uncertain = true;
    if (problem) throw new TimeoutError(problem);
    throw new TimeoutError('No response from the device. Check power and UART settings. The last operation is unconfirmed. Wait 30 seconds before refreshing the status.');
  }
  async requestJson(command, timeout, retries) {
    return JSON.parse(decoder.decode(await this.request(command, undefined, timeout, retries)));
  }
  async helloTTL({ cancelled = () => false, progress = () => {} } = {}) {
    if (this.sequence !== 0 || this.uncertain) throw new Error('Start a new USB–TTL connection.');
    const start = performance.now();
    for (let probe = 0; !cancelled(); probe++) {
      const elapsed = performance.now() - start;
      if (elapsed >= ttlConnectLimit) {
        this.uncertain = true;
        throw new TimeoutError('No reply from QuadREC after 35 seconds. Close other serial tools and check the port, power and setup pins. Start with BOOT released. Use Flash blank board only for first installation or recovery.');
      }
      progress(elapsed, ttlConnectLimit);
      const timeout = Math.min(ttlProbeWindows[probe] ?? 1300, ttlConnectLimit - elapsed);
      try {
        return await this.info(true, timeout, 1, { summaryOnly: true });
      } catch (error) {
        // Only replay an unanswered HELLO with the same session and sequence.
        // A serial write timeout does not set uncertain and must propagate.
        if (!(error instanceof TimeoutError) || !this.uncertain || this.sequence !== 0) throw error;
        this.uncertain = false;
      }
    }
    return null;
  }
  async info(hello = false, timeout = 5000, retries = 3, { summaryOnly = false, helloTimeout = timeout } = {}) {
    const value = await this.requestJson(hello ? CMD.HELLO : CMD.INFO, hello ? helloTimeout : timeout, retries);
    if (value.product !== 'RotorREC' || value.protocol !== 1 || !Object.hasOwn(BOARDS, value.board)) throw new Error('Unsupported device or protocol.');
    return summaryOnly ? value : this.readDetails(value, timeout, retries);
  }
  async readDetails(value, timeout = 5000, retries = 3) {
    if (value.telemetry_version === 1) value.telemetry = await this.requestJson(CMD.TELEMETRY, timeout, retries);
    if (value.diag_v === 1) value.diagnostics = await this.requestJson(CMD.DIAGNOSTICS, timeout, retries);
    if (value.osd_layout_version === 1) {
      const layouts = await this.request(CMD.OSD_LAYOUT, undefined, timeout, retries);
      if (layouts.length !== 514) throw new Error('Incomplete OSD layout response.');
      value.osd_layout = decodeLayout(layouts.subarray(0, 257)); value.saved_osd_layout = decodeLayout(layouts.subarray(257));
    }
    return value;
  }
  async setUartDirection(current, direction) {
    if (!validDirection(direction) || !supportsDirection(current.diagnostics))
      throw new Error('UART direction unavailable or invalid.');
    await this.request(CMD.UART_DIRECTION, Uint8Array.of(direction));
    const saved = await this.info();
    if (saved.diagnostics?.saved_uart_direction !== direction ||
        saved.diagnostics.uart_direction !== current.diagnostics.uart_direction)
      throw new Error('Could not verify UART direction. Refresh status before restarting.');
    return saved;
  }
  async setDjiWake(current, enabled) {
    const peer = current.wake_peer;
    if (current.camera !== 1 || ![0, 1].includes(current.dji_wake) ||
        typeof enabled !== 'boolean' || !hasWakePeer(current))
      throw new Error('Pair and save a DJI R SDK camera on supported firmware first.');
    await this.request(CMD.DJI_WAKE, Uint8Array.of(Number(enabled), ...peer.match(/../g).map(b => parseInt(b, 16))));
    const saved = await this.info();
    if (saved.camera !== 1 || saved.wake_peer !== peer || saved.dji_wake !== Number(enabled))
      throw new Error('Could not verify auto wake for this camera. Refresh status and check the saved address.');
    return saved;
  }
  async nearby() {
    const list = await this.requestJson(CMD.NEARBY);
    if (!Number.isInteger(list.id) || list.id < 1 || list.id > 0xffffffff ||
        !Array.isArray(list.cameras) || list.cameras.length > 8 ||
        list.cameras.some(c => !/^(?:[0-9A-F]{2}:){5}[0-9A-F]{2}$/.test(c.address) ||
          ![0, 1].includes(c.type) || !Number.isInteger(c.rssi) || typeof c.name !== 'string'))
      throw new Error('Invalid camera list. Scan again.');
    return list;
  }
  async chooseCamera(list, index) {
    if (list.state !== 'ready' || !Number.isInteger(index) || index < 0 || index >= list.cameras.length)
      throw new Error('Choose a camera from the current scan.');
    await this.request(CMD.CHOOSE, join(u32(list.id), Uint8Array.of(index)));
  }
  async requestReboot() {
    try { await this.request(CMD.REBOOT, undefined, 1000, 1); }
    catch (error) { if (!(error instanceof TimeoutError)) throw error; }
  }
  async reboot(expected = {}) {
    await this.requestReboot();
    return this.waitForBoot(expected);
  }
  async waitForBoot(expected = {}) {
    this.reset(); const deadline = performance.now() + 40000;
    let probe = 0;
    while (performance.now() < deadline) {
      try {
        const timeout = Math.min(5000, Math.max(1, deadline - performance.now()));
        const helloTimeout = Math.min(bootProbeWindows[probe] ?? timeout, timeout);
        const value = await this.info(this.sequence === 0, timeout, 1, { helloTimeout });
        if (value.pending_verify) { await sleep(500); continue; }
        for (const [key, expectedValue] of Object.entries(expected)) if (value[key] !== expectedValue) throw new Error(`The value of ${key} differs after restart. The device may have rolled back.`);
        return value;
      } catch (error) {
        if (!(error instanceof TimeoutError)) throw error;
        // An acknowledged pending image can crash and reboot before the next INFO.
        // Start a fresh session in that case. Otherwise retry the same unacknowledged HELLO.
        if (this.sequence > 0) {
          this.reset(); probe = 0;
          await sleep(200);
        } else {
          // A reboot can drop the first HELLO. Replay only that same, read-only
          // packet. Slow links still get the full response window on later tries.
          this.uncertain = false;
          if (probe < bootProbeWindows.length) probe++;
          else await sleep(200);
        }
      }
    }
    throw new TimeoutError('Could not verify the restart. Reconnect and check the version, fingerprint and settings.');
  }
  async resetDevice(scope) {
    if (scope !== 1 && scope !== 2) throw new Error('Invalid reset scope.');
    const current = await this.info();
    if (current.reset_capable !== 1) throw new Error('Update the firmware to enable resets.');
    await this.request(CMD.RESET, Uint8Array.of(scope));
    if ((await this.info()).reset_pending !== scope) throw new Error('The reset request was not saved. Refresh the device status.');
    if (scope === 2 && current.wifi_active) {
      // Factory reset removes AP credentials. This connection cannot verify the next boot.
      await this.requestReboot();
      return null;
    }
    const value = await this.reboot({reset_pending: 0, storage_error: 0});
    if (scope === 1 && !decodeSettings(value.settings_raw).link_paused)
      throw new Error('Link Pause is off after clearing pairings. Check the settings again.');
    return value;
  }
  async setSettings(changes) {
    // INFO includes both saved settings words and all capability flags.
    const current = await this.info(false, 5000, 3, { summaryOnly: true });
    const extended = current.control_raw !== undefined;
    const extra = extended ? savedControl(current) : {};
    const keys = [...Object.keys(savedSettings(current)), ...Object.keys(extra)];
    if (Object.keys(changes).some(key => !keys.includes(key))) throw new Error('This firmware does not support the selected settings. Update the firmware first.');
    const value = { ...savedSettings(current), ...extra, ...changes };
    if ((value.hilight_user || !value.gopro_auto_wake) && current.gopro_controls !== 1) throw new Error('Update the firmware to enable GoPro controls.');
    if (current.action2_controls !== 1 && (Object.hasOwn(changes, 'action2_auto_video') || value.action2_auto_video))
      throw new Error('Update the firmware to enable automatic video mode on Action 2.');
    if (Object.hasOwn(changes, 'action2_auto_video') && current.camera !== 2)
      throw new Error('Select Action 2 first.');
    value.owns_extra_lines ||= value.osd_lines === 4;
    const raw = encodeSettings(value), expected = { settings_raw: raw };
    let payload = u32(raw);
    if (extended) { expected.control_raw = encodeControl(value); payload = join(payload, u32(expected.control_raw)); }
    if (current.tx !== undefined) {
      if (!extended || ![0, 1, 2].includes(value.tx)) throw new Error('Invalid Bluetooth transmit power.');
      expected.tx = value.tx;
      payload = join(payload, Uint8Array.of(value.tx));
    }
    await this.request(CMD.SETTINGS, payload); return this.reboot(expected);
  }
  async setLayout(rows, lines) {
    const current = await this.info(false, 5000, 3, { summaryOnly: true });
    if (current.osd_layout_version !== 1) throw new Error('Update the firmware to edit the OSD layout.');
    if (lines !== undefined && (![2, 4].includes(lines) || current.settings_raw === undefined))
      throw new Error('Cannot set the line count on this device.');
    await this.request(CMD.SET_OSD_LAYOUT, encodeLayout(rows, current.action2_controls === 1));
    // Layout and line count live in separate records. Merge only the count
    // into the device's saved settings and verify both after a single reboot.
    try {
      const saved = await this.info();
      if (JSON.stringify(saved.saved_osd_layout) !== JSON.stringify(rows)) throw new Error('The saved OSD layout differs from the requested layout.');
      const changeCount = lines !== undefined && savedSettings(saved).osd_lines !== lines;
      const value = changeCount ? await this.setSettings({osd_lines: lines}) : await this.reboot();
      if (JSON.stringify(value.osd_layout) !== JSON.stringify(rows)) throw new Error('The OSD layout differs after restart.');
      if (lines !== undefined && decodeSettings(value.settings_raw).osd_lines !== lines)
        throw new Error('The OSD line count differs after restart.');
      return value;
    } catch (error) {
      throw new Error('OSD save incomplete. Reconnect and check the line count and layout. ' + error.message, {cause: error});
    }
  }
  async negotiateSpeed() {
    // Direct USB–TTL or a Betaflight session with confirmed variable line coding.
    if (!this.port.dynamicBaud) return false;
    await this.request(CMD.OTA_BAUD, u32(OTA_BAUD), 1000, 1);
    let probing = false;
    try {
      await this.port.reopen(OTA_BAUD);
      await sleep(55);
      probing = true;
      const reply = await this.request(CMD.OTA_PROBE, undefined, 350, 3);
      if (reply.length === 4 && view(reply).getUint32(0, true) === OTA_BAUD) return true;
    } catch (error) {
      if (probing && !(error instanceof TimeoutError)) throw error;
    }
    // No erase has started. Wait for the firmware's 3 s rate guard, then
    // replay only the same read-only probe if its acknowledgement was lost.
    await this.port.reopen(NORMAL_BAUD);
    await sleep(3300);
    if (this.uncertain) {
      this.uncertain = false;
      await this.request(CMD.OTA_PROBE, undefined, 500, 2);
    }
    await this.info(false, 1200, 2, { summaryOnly: true });
    return false;
  }
  async update(pkg, progress = () => {}, cancelled = () => false, expectedDevice) {
    const { metadata, image } = pkg, current = await this.info();
    const problem = updateProblem(pkg, current);
    if (problem) throw new Error(problem);
    if (expectedDevice && (current.capacity !== expectedDevice.capacity || current.version !== expectedDevice.version ||
        current.elf_sha256 !== expectedDevice.elf_sha256 || current.camera_busy || current.reset_pending))
      throw new Error('Device status changed. Reconnect and check the update again.');
    const payload = new Uint8Array(104); payload.set(u32(image.length)); payload.set(u32(metadata.layout), 4);
    payload.set(encoder.encode(metadata.board), 8); payload.set(encoder.encode(metadata.version), 40);
    payload.set(Uint8Array.from(metadata.sha256.match(/../g), b => parseInt(b, 16)), 72);
    const expected = { version: metadata.version, elf_sha256: metadata.elf_sha256 };
    // Reinstalling the identical image must still prove that the boot slot switched.
    if (metadata.elf_sha256 === current.elf_sha256 && [0, 1].includes(current.ota_slot))
      expected.ota_slot = 1 - current.ota_slot;
    const serial = typeof this.port.reopen === 'function';
    const fast = serial && !this.port.standardOnly && current.fast_ota === 1 && !current.wifi_active;
    let endStarted = false, started = false, high = false, blocks = null;
    const report = (phase, sent = 0) => progress({ phase, sent, total: image.length,
      baud: serial ? (high ? OTA_BAUD : NORMAL_BAUD) : null, compressed: !!blocks });
    const checkCancel = () => {
      if (cancelled()) throw new Error('Update canceled. The original firmware remains selected.');
    };
    try {
      checkCancel();
      if (fast) {
        report('prepare');
        blocks = await packBlocks(image, cancelled);
        checkCancel();
        high = await this.negotiateSpeed();
        checkCancel();
        report('erase');
      }
      if (blocks) {
        try { await this.request(CMD.Z_BEGIN, payload, 8000, 3); }
        catch (error) {
          if (!(error instanceof DeviceError) || error.code !== 0x101) throw error;
          blocks = null; // Receiver could not allocate scratch space. No active OTA.
        }
      }
      if (!blocks) await this.request(CMD.BEGIN, payload);
      started = true;
      let offset = 0, sent = 0;
      for (const { bytes, length } of blocks || [{ bytes: image, length: image.length }]) {
        for (let i = 0; i < bytes.length; i += 1024) {
          checkCancel();
          const chunk = bytes.subarray(i, i + 1024);
          const last = i + chunk.length === bytes.length;
          const cmd = blocks ? (last ? CMD.Z_LAST : CMD.Z_DATA) : CMD.DATA;
          await this.request(cmd, join(u32(offset), chunk), high && blocks ? (last ? 800 : 350) : 5000, high ? 4 : 3);
          offset += chunk.length;
          if (!blocks || last) {
            sent += blocks ? length : chunk.length;
            report('transfer', sent);
          }
        }
      }
      checkCancel();
      endStarted = true;
      report('verify', image.length);
      try { await this.request(CMD.END); }
      catch (error) {
        if (!(error instanceof TimeoutError)) throw error;
        // A lost commit reply may already have selected the image. Never ABORT or start over.
        if (high) await this.port.reopen(NORMAL_BAUD);
        return await this.waitForBoot(expected);
      }
      await this.requestReboot();
      if (high) await this.port.reopen(NORMAL_BAUD);
      return await this.waitForBoot(expected);
    } catch (error) {
      if (!endStarted && !this.uncertain) {
        try {
          if (started) await this.request(CMD.ABORT, undefined, 1000, 1);
          if (high) await this.request(CMD.OTA_BAUD, u32(NORMAL_BAUD), 1000, 1);
        } catch { this.uncertain = true; }
      }
      if (serial && this.port.baudRate !== NORMAL_BAUD) {
        try { await this.port.reopen(NORMAL_BAUD); } catch { this.uncertain = true; }
      }
      if (endStarted) throw new Error(`Could not verify startup after submitting the update. ${error.message} Wait at least 30 seconds before checking device status. A completed transfer alone does not confirm a successful update.`);
      throw error;
    }
  }
}
function mspPort(text, requested) {
  const ports = [], settings = new Map();
  for (const line of text.split(/\r?\n/)) {
    const row = /^serial (UART)?(\d+) (\d+) (\d+) /.exec(line);
    if (row && (Number(row[3]) & 1)) {
      // Only legacy numeric port identifiers are zero-based.
      const uart = Number(row[2]) + (row[1] ? 0 : 1);
      if (uart >= 1 && uart <= 20)
        ports.push({uart, target: row[1] ? 'UART' + uart : String(uart - 1), baud: row[4]});
    }
    const field = /^set (msp_\d+_(?:uart|baud)) = (\S+)$/.exec(line);
    if (field) {
      if (settings.has(field[1])) throw new Error('Duplicate MSP setting in Betaflight response.');
      settings.set(field[1], field[2]);
    }
  }
  for (const [key, target] of settings) {
    if (!key.endsWith('_uart') || !/^UART(?:[1-9]|1\d|20)$/.test(target)) continue;
    const baudKey = key.replace(/_uart$/, '_baud');
    ports.push({uart: Number(target.slice(4)), target, baudKey, baud: settings.get(baudKey)});
  }
  const matches = requested === '' ? ports : ports.filter(p => p.uart === Number(requested));
  if (matches.length !== 1) throw new Error(`Select the UART connected to QuadREC. Available MSP ports (${ports.map(p => 'UART' + p.uart).join(', ') || 'none'}).`);
  return matches[0];
}
function checkedUart(port) {
  if (port.baud !== '115200') throw new Error('Enable MSP at 115200 baud on the selected UART in Betaflight.');
  return port.uart;
}
export function selectUart(text, requested = '') {
  return checkedUart(mspPort(text, requested));
}
const cliDecoder = new TextDecoder();
async function cliResponse(port, command, forwarding = false) {
  await port.write(encoder.encode(`${command}\r\n`)); let text = ''; const deadline = performance.now() + 3000;
  while (performance.now() < deadline) {
    const bytes = await port.read(100); text += cliDecoder.decode(bytes);
    if (forwarding) {
      if (text.includes('Forwarding')) return text;
      if (text.length > 65536) break;
      continue;
    }
    if (text.length > 65536) throw new Error('CLI response too long.');
    if (!bytes.length && /(?:^|\r?\n)# $/.test(text)) return text;
  }
  if (forwarding) throw new TimeoutError('Betaflight did not confirm passthrough. If it is active, select “Already in passthrough mode” and reconnect.');
  throw new TimeoutError('No response from the Betaflight CLI. Close Betaflight Configurator. If passthrough is active, select “Already in passthrough mode”.');
}
export async function enterPassthrough(port, requested = '', log = () => {}) {
  // A complete Betaflight banner and prompt let us proceed immediately.
  // Keep the original 300 ms entry window for silent or older CLI builds.
  port.clear();
  await port.write(encoder.encode('#'));
  let banner = '';
  const entryDeadline = performance.now() + 300;
  while (performance.now() < entryDeadline) {
    const chunk = await port.read(Math.max(1, entryDeadline - performance.now()));
    if (!chunk.length) break;
    banner += cliDecoder.decode(chunk);
    if (banner.length > 65536) throw new Error('CLI response too long.');
    if (/(?:^|\n)(?:Entering CLI Mode[^\n]*|CLI\r?)\n/.test(banner) && /\n# $/.test(banner)) break;
  }
  port.clear();
  const version = await cliResponse(port, 'version'); if (!version.includes('Betaflight')) throw new Error('Betaflight was not detected on this serial port.');
  const selected = mspPort(await cliResponse(port, 'serial'), requested);
  if (selected.baud === undefined) {
    // Newer CLI listings omit default rates. Read only the selected MSP slot.
    const reply = await cliResponse(port, 'get ' + selected.baudKey);
    const prefix = selected.baudKey + ' = ';
    const values = reply.split(/\r?\n/).filter(line => line.startsWith(prefix));
    if (values.length !== 1) throw new Error('Cannot verify the selected MSP baud rate.');
    selected.baud = values[0].slice(prefix.length);
  }
  const uart = checkedUart(selected);
  log(`Betaflight detected. Enabling passthrough on UART${uart}.`);
  const variable = typeof port.reopen === 'function' && !port.standardOnly;
  const reply = await cliResponse(port, `serialpassthrough ${selected.target} ${variable ? 0 : NORMAL_BAUD} rxtx`, true);
  port.dynamicBaud = variable && /Port1 baud rate change over USB enabled/i.test(reply);
  if (port.dynamicBaud) log('USB baud switching available for firmware updates.');
  return uart;
}
