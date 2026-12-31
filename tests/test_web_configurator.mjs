import test from 'node:test';
import { readFileSync } from 'node:fs';
import assert from 'node:assert/strict';
import { deflateRawSync, inflateSync } from 'node:zlib';
import { Client, CMD, Parser, TimeoutError, crc32, decodeSettings, decodeControl, encodeControl, encodeLayout, decodeLayout, encode, encodeSettings, enterPassthrough, imageMetadata, loadPackage, selectUart, u32 } from '../tools/web-configurator/protocol.mjs';
import { SerialTransport } from '../tools/web-configurator/serial.mjs';
import { HttpTransport } from '../tools/web-configurator/http.mjs';
import { sha256Fallback, sha256 } from '../tools/web-configurator/sha256.mjs';
import { createHash, randomBytes } from 'node:crypto';
import { settingsPolicy, pairingBlock, sampleLayout, controlHistory, action2Link, pairingFailure } from '../tools/web-configurator/setup.mjs';

test('Action 2 link details use confirmed mode and live signal only', () => {
  const a2 = {v: 1, sender: 83, rssi: -67, links: 3, drops: 2, scans: 7, probes: 2,
    reason: 8, timeouts: 1, ready_ms: 27000, reconnect_ms: 2430};
  const info = {camera: 2, phase: 7, diagnostics: {a2}};
  assert.equal(action2Link(info).role, 'Remote');
  assert.equal(action2Link(info).signal, '-67 dBm');
  assert.equal(Object.fromEntries(action2Link(info).rows)['Last disconnect to approval'], '2.4 s');
  assert.equal(Object.fromEntries(action2Link(info).rows)['Saved Action 2 cameras'], undefined);
  Object.assign(a2, {saved: 2, recent: '00ABCD,556677', board_id: '0012'});
  const rows = Object.fromEntries(action2Link(info).rows);
  assert.equal(rows['Saved Action 2 cameras'], '2 / 5');
  assert.equal(rows['Address endings, most recent first'], '00ABCD · 556677');
  assert.equal(rows['Board ID ending'], '0012');
  a2.sender = 2; a2.rssi = -128;
  assert.equal(action2Link(info).role, 'App');
  assert.equal(action2Link(info).signal, '');
  assert.equal(action2Link({...info, phase: 8}).role, '');
  assert.equal(action2Link({...info, wifi_active: true}), null);
  assert.equal(action2Link({camera: 2}), null);
  a2.step = 'discovery_timeout';
  assert.match(pairingFailure(info), /too long/);
  a2.issue = 'approval';
  assert.match(pairingFailure(info), /approve/);
  assert.match(pairingFailure({camera: 2, phase: 9}), /not found/);
});

test('combined layout save verifies the count and reports a partial write without claiming success', async () => {
  const client = new Client({}), rows = ['A', 'B', 'C', 'D'], requests = [];
  const base = {osd_layout_version: 1, settings_raw: 0x01000050, saved_osd_layout: rows};
  client.info = async () => base;
  client.request = async cmd => requests.push(cmd);
  await assert.rejects(client.setLayout(rows, 3), /line count/);
  assert.deepEqual(requests, []);
  client.setSettings = async changes => {
    assert.deepEqual(changes, {osd_lines: 4});
    throw new Error('interrupted');
  };
  await assert.rejects(client.setLayout(rows, 4), /OSD save incomplete.*interrupted/);
  assert.deepEqual(requests, [CMD.SET_OSD_LAYOUT]);
  client.reboot = async () => ({...base, osd_layout: rows, settings_raw: 0x01040054});
  await assert.rejects(client.setLayout(rows, 2), /line count differs/);
  client.reboot = async () => ({...base, osd_layout: rows});
  await client.setLayout(rows, 2);
  assert.ok(requests.every(cmd => cmd === CMD.SET_OSD_LAYOUT), 'no settings write for matching count');
});

test('module UART direction requires firmware support and readback before restart', async () => {
  const client = new Client({}), writes = [];
  client.request = async (cmd, data) => writes.push([cmd, ...data]);
  const current = {diagnostics: {uart_direction: 1, saved_uart_direction: 1}};
  await assert.rejects(client.setUartDirection({}, 0), /unavailable/);
  for (const bad of [3, -1, 1.5, '2', null]) await assert.rejects(client.setUartDirection(current, bad), /invalid/);
  assert.equal(writes.length, 0);
  for (const mode of [0, 1, 2]) {
    client.info = async () => ({diagnostics: {uart_direction: 1, saved_uart_direction: mode}});
    await client.setUartDirection(current, mode);
  }
  assert.deepEqual(writes, [[25, 0], [25, 1], [25, 2]]);
  await assert.rejects(client.setUartDirection(current, 0), /verify/);
  client.info = async () => ({diagnostics: {uart_direction: 2, saved_uart_direction: 2}});
  await assert.rejects(client.setUartDirection(current, 2), /verify/);
});

test('DJI wake writes only for a saved R SDK peer and checks the exact readback', async () => {
  const client = new Client({});
  const current = {camera: 1, wake_peer: '1823170A01FE01', dji_wake: 0};
  const writes = [];
  client.request = async (cmd, data) => writes.push([cmd, ...data]);
  for (const change of [{camera: 2}, {camera: 3}, {camera: 4}, {dji_wake: undefined},
    {wake_peer: ''}, {wake_peer: '00000000000001'}, {wake_peer: '1823170A01FE02'}, {profile_save_error: 1}])
    await assert.rejects(client.setDjiWake({...current, ...change}, true), /Pair and save/);
  assert.equal(writes.length, 0);
  client.info = async () => ({...current, dji_wake: 1});
  const saved = await client.setDjiWake(current, true);
  client.info = async () => current;
  assert.equal(await client.setDjiWake(saved, false), current);
  assert.deepEqual(writes, [1,0].map(bit => [23, bit, 0x18, 0x23, 0x17, 10, 1, 254, 1]));
  await assert.rejects(client.setDjiWake(current, true), /verify/);
  client.info = async () => ({...saved, wake_peer: '1823170A01FE00'});
  await assert.rejects(client.setDjiWake(current, true), /verify/);
});

test('camera picker validates list and sends scan id plus explicit zero-based slot', async () => {
  const client = new Client({});
  const camera = {name: 'Test', address: 'AB:12:34:56:78:90', type: 1, rssi: -40};
  const list = {id: 0xfedcba98, state: 'ready', cameras: [camera]};
  let payload;
  client.request = async (command, data) => {
    if (command === CMD.NEARBY) return new TextEncoder().encode(JSON.stringify(list));
    assert.equal(command, CMD.CHOOSE);
    payload = [...data];
  };
  const scan = await client.nearby();
  await assert.rejects(client.chooseCamera(scan, -1));
  await assert.rejects(client.chooseCamera(scan, 1));
  await assert.rejects(client.chooseCamera({...scan, state: 'waiting'}, 0));
  assert.equal(payload, undefined);
  await client.chooseCamera(scan, 0);
  assert.deepEqual(payload, [0x98, 0xba, 0xdc, 0xfe, 0]);
  for (const cameras of [[{...camera, type: 2}], [{...camera, address: 'BAD'}], Array(9).fill(camera)]) {
    list.cameras = cameras;
    await assert.rejects(client.nearby(), /Invalid camera/);
  }
});

test('model controls and mode options follow active firmware and selection', () => {
  const info = {camera: 3, control_raw: 0x01400328, gopro_controls: 1};
  for (const mode of [0, 1, 2, 3, 4]) {
    const options = settingsPolicy(info, 3, mode, true);
    assert.equal(options.delay, [1, 3].includes(mode));
    assert.equal(options.tag, mode !== 4);
    assert.equal(options.user, ![1, 4].includes(mode));
    assert.equal(settingsPolicy(info, 3, mode, false).delay, false);
  }
  for (const camera of [1, 2, 4]) {
    assert.equal(settingsPolicy(info, camera, 0, true).changed, true);
    assert.equal(settingsPolicy({...info, camera}, camera, 0, true).gopro, false);
  }
  assert.equal(settingsPolicy({camera: 2}, 2, 1, true).automatic, false);
});

test('pending pause, Wi-Fi and busy state take priority over a new pairing', () => {
  const info = {camera: 2, phase: 7, recording_valid: 1, settings_raw: 0x01000050};
  assert.equal(pairingBlock(info, 2), '');
  assert.match(pairingBlock({...info, wifi_active: 1}, 2), /Exit Wi-Fi/);
  assert.match(pairingBlock({...info, saved_settings_raw: 0x01000058, wifi_active: 1}, 2), /Link Pause/);
  assert.match(pairingBlock({...info, camera_busy: 1}, 2), /standby/);
  assert.match(pairingBlock({...info, recording: 1}, 2), /standby/);
  assert.match(pairingBlock({...info, recording_valid: 0}, 2), /standby/);
  assert.match(pairingBlock(info, 3), /Save the camera/);
});

test('OSD samples preserve warning priority and distinguish estimates from reported time', () => {
  for (const [scenario, expected] of Object.entries({recording: 'CAM REC ~01:23', standby: 'CAM STANDBY',
    saving: 'CAM BUSY', starting: 'REC STARTING', countdown: 'REC STOP IN 5S', hot: '!CAM TOO HOT',
    review: '!REC STILL ON', failed: '!NOT STOPPED', offline: 'CAM NO LINK', low: '!LOW CAM BAT'})) {
    const rendered = sampleLayout(['', '', '', ''], 4, 2, true, scenario);
    assert.equal(rendered[0].text, expected);
    const custom = sampleLayout(['CUSTOM', '{state}', '{elapsed}', '{battery}'], 4, 2, true, scenario);
    const protectedLine = ['starting', 'countdown', 'review', 'hot', 'failed', 'low'].includes(scenario);
    assert.equal(custom[0].text, protectedLine ? expected : 'CUSTOM');
    assert.equal(custom[1].text, expected);
    if (scenario === 'offline') assert.deepEqual(rendered.map(r => r.text), ['CAM NO LINK', 'CAM BAT --', 'CAM SETTINGS --', 'MEM --']);
    if (scenario === 'low') assert.equal(custom[3].text, 'LOW BAT 8%');
    if (scenario === 'starting') assert.equal(custom[2].text, '--');
  }
  assert.equal(sampleLayout([''], 4, 3, true)[0].text, 'CAM REC 01:23');
  assert.equal(sampleLayout(['0123456789abcdef{battery}'], 2, 2, true)[0].overflow, 'B83%');
  assert.match(sampleLayout(['{bad}'], 2, 2, true, 'hot')[0].error, /valid OSD/);
});
test('OSD fields reflect adapter capabilities and offline data stays unknown', () => {
  const rows = ['{preset} {eis}', '{tags}', '{voltage}', '{format}'];
  for (const [camera, expected] of [[1, ['C1 RS','H--','--','4K 60']], [2, ['-- --','H--','3.98V','4K 60']],
    [3, ['P1 --','H2','--','4K 60']], [4, ['-- --','H--','--','FORMAT --']]]) {
    assert.deepEqual(sampleLayout(rows, 4, camera, true).map(r => r.text), expected);
    assert.deepEqual(sampleLayout(rows, 4, camera, true, 'offline').map(r => r.text), ['-- --','H--','--','FORMAT --']);
  }
  assert.deepEqual(sampleLayout(rows, 4, 2, true)[0].unsupported, ['{preset}', '{eis}']);
});
test('diagnostics report prior FC input, observed warnings and no-data boots separately', () => {
  const render = history => Object.fromEntries(controlHistory({user_mode_id: 41, telemetry: {history}}));
  assert.match(render(undefined).History, /Unavailable/);
  assert.match(render({pending: 'review'})['At pause'], /No automatic stop queued/);
  assert.equal(render({})['Module UART'], undefined);
  assert.equal(render({uart_tx: -1, uart_rx: -1})['Module UART'], undefined);
  assert.match(render({uart_tx: 0, uart_rx: 1, swapped: 0, msp: 0})['Module UART'], /TX GPIO0.*RX GPIO1.*Standard.*Management only/);
  assert.match(render({uart_tx: 19, uart_rx: 18, swapped: 1, msp: 1})['Module UART'], /TX GPIO19.*RX GPIO18.*Swapped.*Betaflight identified/);
  assert.equal(render({armed: -1, user: -1})['FC input'], 'No sample');
  const h = render({fc_age_s: 10, input: 'waiting_low', user: 1, armed: 0, pending: 'stop',
    request: 0, request_age_s: 14, camera: 'standby', camera_age_s: 0, ack_age_s: 55,
    osd: 'rejected', issue: '!NOT STOPPED', issue_warning: '!SD FULL', issue_age_s: 12});
  assert.match(h['FC input'], /200 ms.*Disarmed.*USER2 high.*10 s ago/);
  assert.match(h['Last issue'], /Stop failed.*!SD FULL.*12 s ago/);
  assert.equal(h['Last request'], 'Stop · 14 s ago');
  assert.equal(h['At pause'], 'Stop unconfirmed');
  assert.equal(h['Last OSD write'], 'Rejected');
  assert.match(h['Last OSD ACK'], /55 s ago/);
  assert.match(h.Camera, /standby.*0 s ago/);
});
test('sample templates separate two-line defaults, storage labels, clipping and validation', () => {
  const rows = ['', '', '', ''];
  assert.equal(sampleLayout(rows, 2, 2, false)[1].text, 'CAM BAT 83%');
  for (const [camera, label] of [[2, 'MEM'], [3, 'SD'], [4, 'INT']]) {
    const preview = sampleLayout(rows, 4, camera, true);
    assert.equal(preview[1].text, 'B83% R12:34');
    assert.equal(preview[3].text, label + ' 8240MB');
  }
  const preview = sampleLayout(['{state} {elapsed}', '{voltage}', '{typo}', '{battery}'], 4, 2, false);
  assert.equal(preview[0].clipped, true);
  assert.match(preview[1].error, /Update/);
  assert.match(preview[2].error, /valid OSD/);
  assert.equal(preview[3].text, 'B83%');
});

const text = new TextEncoder();
test('reset verifies the saved request and restart except for a Wi-Fi factory reset', async () => {
  const client = new Client({}); let pending = 0, wifi = 0, rebooted = false;
  client.info = async () => ({reset_capable: 1, reset_pending: pending, wifi_active: wifi});
  client.request = async (cmd, payload) => {
    if (cmd === CMD.RESET) pending = payload[0];
    else { assert.equal(cmd, CMD.REBOOT); rebooted = true; }
  };
  client.reboot = async expected => ({...expected, settings_raw: 0x01000058});
  assert.equal((await client.resetDevice(1)).reset_pending, 0);
  await assert.rejects(client.resetDevice(0), /Invalid reset scope/);
  wifi = 1; assert.equal(await client.resetDevice(2), null); assert.equal(rebooted, true);
  client.info = async () => ({reset_capable: 0});
  await assert.rejects(client.resetDevice(1), /Update the firmware/);
  client.info = async () => ({reset_capable: 1, reset_pending: 0});
  await assert.rejects(client.resetDevice(1), /was not saved/);
});
const join = (...parts) => new Uint8Array(Buffer.concat(parts));
const dataView = b => new DataView(b.buffer, b.byteOffset, b.length);
function image() {
  const b = new Uint8Array(1536), d = dataView(b); b[0] = 0xe9; d.setUint16(12, 5, true); d.setUint32(32, 0xabcd5432, true);
  b.set(text.encode('1.2.0'), 48); b.set(text.encode('rotorrec_esp32c3'), 80); b.fill(0x42, 176, 208); return b;
}
function zip(files, method = 8) {
  const locals = [], central = []; let offset = 0;
  for (const [name, content] of files) {
    const n = text.encode(name), packed = method === 8 ? deflateRawSync(content) : content;
    const local = new Uint8Array(30 + n.length), l = dataView(local); l.setUint32(0, 0x04034b50, true); l.setUint16(4, 20, true);
    l.setUint16(8, method, true); l.setUint32(14, crc32(content), true); l.setUint32(18, packed.length, true); l.setUint32(22, content.length, true); l.setUint16(26, n.length, true); local.set(n, 30);
    const c = new Uint8Array(46 + n.length), d = dataView(c); d.setUint32(0, 0x02014b50, true); d.setUint16(6, 20, true); d.setUint16(10, method, true);
    d.setUint32(16, crc32(content), true); d.setUint32(20, packed.length, true); d.setUint32(24, content.length, true); d.setUint16(28, n.length, true); d.setUint32(42, offset, true); c.set(n, 46);
    locals.push(local, packed); central.push(c); offset += local.length + packed.length;
  }
  const end = new Uint8Array(22), e = dataView(end); e.setUint32(0, 0x06054b50, true); e.setUint16(8, files.length, true); e.setUint16(10, files.length, true);
  e.setUint32(12, central.reduce((sum, p) => sum + p.length, 0), true); e.setUint32(16, offset, true); return join(...locals, ...central, end);
}

test('Python wire golden fixtures, fragmented/corrupt frames and noise', () => {
  assert.equal(Buffer.from(encode(CMD.HELLO, 0x12345678, 0)).toString('hex'), '5252454301017856341200000000000057293b0f');
  assert.equal(Buffer.from(encode(CMD.SETTINGS, 0x12345678, 19, u32(0x01000050))).toString('hex'), '52524543010b78563412130000000400500000011e5d0260');
  const valid = encode(0x81, 42, 19, u32(0)); const corrupt = valid.slice(); corrupt[19] ^= 1;
  const parser = new Parser(), packets = []; for (const b of join(text.encode('$X>noise'), corrupt, valid)) packets.push(...parser.feed(Uint8Array.of(b)));
  assert.equal(packets.length, 1); assert.equal(packets[0].sequence, 19); assert.equal(packets[0].session, 42);
  assert.throws(() => encode(1, 2, 3, new Uint8Array(1041)));
});
test('parser keeps split headers, owns payloads and handles batches over one frame', () => {
  const full = encode(CMD.DATA, 7, 4, new Uint8Array(1040).fill(37));
  for (const n of [1, 2, 3, 16, full.length - 1]) {
    const parser = new Parser();
    const first = join(new Uint8Array(4096), full.subarray(0, n));
    assert.deepEqual(parser.feed(first), []);
    first.fill(0);
    const rest = join(full.subarray(n), full, full.subarray(0, n));
    const replies = parser.feed(rest);
    rest.fill(0);
    assert.equal(replies.length, 2);
    assert.equal(parser.feed(full.subarray(n)).length, 1);
    parser.feed(new Uint8Array(full.length - 1).fill(82));
    for (const reply of replies) assert.deepEqual(reply.payload, full.slice(16, -4));
  }
});
test('settings roundtrip, old ownership retained, corrupt values rejected', () => {
  const defaults = { action2_auto_video: false, gopro_auto_wake: true, hilight_user: 0, user_mode_id: 40, osd_lines: 2, led_percent: 5, low_battery_percent: 0, link_paused: false, owns_extra_lines: false };
  assert.equal(encodeSettings({ ...defaults, hilight_user: 2 }), 0x01200050);
  assert.equal(decodeSettings(0x01200050).hilight_user, 2);
  assert.equal(decodeSettings(0x01a00050).gopro_auto_wake, false);
  assert.equal(encodeSettings({ ...defaults, gopro_auto_wake: false }), 0x01800050);
  for (const hilight_user of [1, 5, true, -1]) assert.throws(() => encodeSettings({ ...defaults, hilight_user }));
  assert.equal(encodeSettings(defaults), 0x01000050); assert.deepEqual(decodeSettings(0x01000050), defaults);
  for (const user of [40, 43]) for (const lines of [2, 4]) for (const percent of [1, 100]) {
    const s = { ...defaults, user_mode_id: user, osd_lines: lines, led_percent: percent, low_battery_percent: 100, link_paused: true, owns_extra_lines: true };
    assert.deepEqual(decodeSettings(encodeSettings(s)), s);
  }
  for (const raw of [0, -1, 2 ** 32, 0x01000000, 0x01000054, 0x02080050, true]) assert.throws(() => decodeSettings(raw));
});

test('Action 2 auto video defaults off, requires capability, and retains adjacent settings', async () => {
  const client = new Client({}), writes = [];
  const info = { settings_raw: 0x01000050, saved_settings_raw: 0x01a40050, gopro_controls: 1 };
  client.info = async () => info;
  client.request = async (cmd, payload) => { assert.equal(cmd, CMD.SETTINGS); writes.push(dataView(payload).getUint32(0, true)); };
  client.reboot = async expected => Object.assign(info, expected, {saved_settings_raw: expected.settings_raw});
  assert.equal(decodeSettings(0x01000050).action2_auto_video, false);
  assert.equal(encodeSettings({ ...decodeSettings(0x01000050), action2_auto_video: true }), 0x01080050);
  for (const action2_auto_video of [true, false]) await assert.rejects(client.setSettings({ action2_auto_video }), /Action 2/);
  info.action2_controls = 1;
  info.camera = 4;
  await assert.rejects(client.setSettings({ action2_auto_video: true }), /Action 2/);
  info.camera = 2;
  await assert.rejects(client.setSettings({ action2_auto_video: 1 }), /Action 2/);
  await client.setSettings({ action2_auto_video: true });
  await client.setSettings({ led_percent: 6 });
  await client.setSettings({ action2_auto_video: false });
  assert.deepEqual(writes, [0x01ac0050, 0x01ac0060, 0x01a40060]);
});

test('OSD templates validate known tokens and require saved plus reboot readback', async () => {
  const rows = ['{state}', '{battery} {remaining}', 'TEST {format}', '{preset} {tags} {eis}'];
  assert.deepEqual(decodeLayout(encodeLayout(rows)), rows);
  for (const row of ['{typo}', '{state', '}', '\u20ac\u20ac\u20ac', 'X'.repeat(64), '{mode}'.repeat(9)])
    assert.throws(() => encodeLayout([row, '', '', '']));
  const client = new Client({}); let saved;
  client.info = async () => ({osd_layout_version: 1, saved_osd_layout: saved});
  client.request = async (command, payload) => { assert.equal(command, CMD.SET_OSD_LAYOUT); saved = decodeLayout(payload); };
  client.reboot = async () => ({osd_layout: saved});
  assert.deepEqual((await client.setLayout(rows)).osd_layout, rows);
  const extended = ['{voltage} {bat_temp}', '{current}', '{space} {total}', '{mode}'];
  await assert.rejects(client.setLayout(extended), /Update the firmware/);
  assert.deepEqual(saved, rows);
  client.info = async () => ({osd_layout_version: 1, action2_controls: 1, saved_osd_layout: saved});
  assert.deepEqual((await client.setLayout(extended)).osd_layout, extended);
  client.reboot = async () => ({osd_layout: ['', '', '', '']});
  await assert.rejects(client.setLayout(rows), /OSD layout differs after restart/);
});
test('record settings migrate, preserve legacy fields and verify both words after restart', async () => {
  const control = { record_mode: 0, stop_delay_seconds: 5, auto_record: true, auto_stop: true,
    low_remaining_seconds: 0, heads_up_warnings: true };
  assert.equal(encodeControl(control), 0x01400328);
  assert.deepEqual(decodeControl(0x01400328), control);
  for (const raw of [0, -1, true, 0x02000000, 0x01800000, 0x010000f8, 0x01000007]) assert.throws(() => decodeControl(raw));
  const client = new Client({}), writes = [];
  client.info = async () => ({ settings_raw: 0x01000050, control_raw: encodeControl(control) });
  client.request = async (cmd, payload) => writes.push({ cmd, payload });
  client.reboot = async expected => expected;
  const result = await client.setSettings({ record_mode: 3, stop_delay_seconds: 30, auto_stop: false });
  assert.equal(writes[0].cmd, CMD.SETTINGS); assert.equal(writes[0].payload.length, 8);
  assert.equal(dataView(writes[0].payload).getUint32(4, true), result.control_raw);
  assert.deepEqual(decodeControl(result.control_raw), { ...control, record_mode: 3, stop_delay_seconds: 30, auto_stop: false });
  client.info = async () => ({ settings_raw: 0x01000050 });
  await assert.rejects(client.setSettings({ record_mode: 1 }), /does not support/);
  assert.equal(writes.length, 1);
});

test('BLE power uses the ninth byte only on supporting firmware and verifies restart', async () => {
  const client = new Client({});
  const info = { settings_raw: 0x01000050, control_raw: 0x01400328 };
  client.info = async () => info;
  client.reboot = async expected => expected;
  await assert.rejects(client.setSettings({tx: 1}), /does not support/);
  info.tx = 0;
  for (const tx of [1, 2, 0]) {
    client.request = async (cmd, payload) => {
      assert.equal(cmd, CMD.SETTINGS);
      assert.equal(payload.length, 9);
      assert.equal(payload[8], tx);
    };
    assert.equal((await client.setSettings({tx})).tx, tx);
  }
  await assert.rejects(client.setSettings({tx: 3}), /Invalid Bluetooth/);
});

test('UART selection never probes other peripherals or guesses among MSP candidates', () => {
  const ports = 'serial 20 1 115200 0 0 0\r\nserial 0 64 115200 0 0 0\r\nserial 2 1 115200 0 0 0\r\n';
  assert.equal(selectUart(ports), 3); assert.equal(selectUart(ports, '3'), 3); assert.throws(() => selectUart(ports, '1'));
  assert.throws(() => selectUart(ports + 'serial 1 1 115200 0 0 0\n')); assert.throws(() => selectUart('serial 0 1 57600 0 0 0\n'));
});
const uartCases = JSON.parse(readFileSync(new URL('./uart_cases.json', import.meta.url), 'utf8'));
for (const sample of uartCases) test('CLI UART: ' + sample.name, async () => {
  const writes = [], queue = [];
  const port = {
    clear() { queue.length = 0; },
    async write(bytes) {
      const command = new TextDecoder().decode(bytes).trim();
      writes.push(command);
      if (command === '#') return;
      if (command.startsWith('serialpassthrough ')) {
        queue.push(text.encode('Forwarding'));
        return;
      }
      const output = command === 'version' ? '# Betaflight / STM32' :
        command === 'serial' ? sample.serial : command === sample.get ? sample.reply : null;
      assert.notEqual(output, null, command);
      queue.push(text.encode(output.replaceAll('\n', '\r\n') + '\r\n# '));
    },
    async read() { return queue.shift() ?? new Uint8Array(); }
  };
  const result = enterPassthrough(port, sample.uart?.toString() ?? '');
  const expected = ['#', 'version', 'serial'];
  if (sample.get) expected.push(sample.get);
  if (sample.target) {
    assert.equal(await result, 3);
    expected.push('serialpassthrough ' + sample.target + ' 115200 rxtx');
  } else await assert.rejects(result, /UART|MSP/);
  assert.deepEqual(writes, expected);
});
test('CLI recognizes fragmented full and compact entry banners before checking the UART', async () => {
  for (const banner of ['Entering CLI Mode, type help', 'CLI']) {
    const queue = [], writes = [];
    const port = {
      clear() { assert.equal(queue.length, 0); },
      async write(bytes) {
        const command = new TextDecoder().decode(bytes).trim(); writes.push(command);
        if (command === '#') queue.push('\r\n' + banner + '\r\n\r\n#', ' ');
        if (command === 'version') queue.push('# Betaflight / STM32\r\n# ');
        if (command === 'serial') queue.push('serial 2 1 115200 0 0 0\r\n# ');
        if (command.startsWith('serialpassthrough')) queue.push('Forwarding');
      },
      async read() { return text.encode(queue.shift() ?? ''); }
    };
    assert.equal(await enterPassthrough(port), 3);
    assert.deepEqual(writes, ['#', 'version', 'serial', 'serialpassthrough 2 115200 rxtx']);
  }
});
test('CLI handles fragmented # Betaflight prefix and waits for an idle prompt', async () => {
  let queue = [], command = ''; const writes = [];
  const port = {
    clear() { queue = []; },
    async write(bytes) {
      command = new TextDecoder().decode(bytes); writes.push(command);
      if (command === 'version\r\n') queue.push(text.encode('\r\n# '), text.encode('Betaflight 4.5\r\n# '));
      if (command === 'serial\r\n') queue.push(text.encode('\r\nserial 2 1 115200 0 0 0\r\n# '));
      if (command === 'serialpassthrough 2 115200 rxtx\r\n') queue.push(text.encode('Forwarding'));
    }, async read() { return queue.shift() ?? new Uint8Array(); }
  };
  assert.equal(await enterPassthrough(port), 3); assert.equal(writes.at(-1), 'serialpassthrough 2 115200 rxtx\r\n');
});
test('ZIP stored/deflated packages verify descriptor, manifest, CRC and exact entries', async () => {
  const app = image(), metadata = await imageMetadata(app), manifest = text.encode(JSON.stringify(metadata));
  for (const method of [0, 8]) assert.deepEqual((await loadPackage(zip([['manifest.json', manifest], ['app.bin', app]], method))).metadata, metadata);
  await assert.rejects(loadPackage(zip([['manifest.json', manifest], ['app.bin', app], ['extra', new Uint8Array()]])));
  await assert.rejects(loadPackage(zip([['manifest.json', manifest], ['manifest.json', manifest]])));
  await assert.rejects(loadPackage(zip([['manifest.json', text.encode(JSON.stringify({ ...metadata, board: 'rotorrec_esp32c6' }))], ['app.bin', app]])));
  const corrupt = zip([['manifest.json', manifest], ['app.bin', app]], 0); corrupt[45] ^= 1; await assert.rejects(loadPackage(corrupt));
  const wrongChip = app.slice(); wrongChip[12] = 13; await assert.rejects(imageMetadata(wrongChip));
});

test('without a deflate decoder only compressed ZIPs are unavailable', async t => {
  const original = globalThis.DecompressionStream;
  t.after(() => { globalThis.DecompressionStream = original; });
  globalThis.DecompressionStream = undefined;
  const app = image(), manifest = text.encode(JSON.stringify(await imageMetadata(app)));
  const entries = [['manifest.json', manifest], ['app.bin', app]];
  assert.deepEqual((await loadPackage(zip(entries, 0))).image, app);
  await assert.rejects(loadPackage(zip(entries, 8)), /cannot decompress/);
});

class Peripheral {
  constructor() { this.queue = []; this.cache = new Map(); this.requests = []; this.received = new Uint8Array(); this.version = 'old'; this.elf = 'old'; this.dropData = true; this.committed = false; }
  async write(wire) {
    const key = Buffer.from(wire).toString('hex'); this.requests.push(wire);
    if (this.cache.has(key)) { this.queue.push(this.cache.get(key)); return; }
    const packet = new Parser().feed(wire)[0]; let output = new Uint8Array();
    switch (packet.command) {
      case CMD.HELLO: case CMD.INFO:
        output = text.encode(JSON.stringify({ product: 'RotorREC', protocol: 1, board: 'rotorrec_esp32c3', layout: 1, capacity: 65536, fast_ota: this.fast, ota_slot: this.slot, pending_verify: 0, version: this.version, elf_sha256: this.elf })); break;
      case CMD.OTA_BAUD: this.rate = dataView(packet.payload).getUint32(0, true); break;
      case CMD.OTA_PROBE: output = u32(this.rate); break;
      case CMD.Z_BEGIN:
        this.zOffset = 0; this.pending = new Uint8Array();
        this.expectedSize = dataView(packet.payload).getUint32(0, true); break;
      case CMD.Z_DATA: case CMD.Z_LAST:
        assert.equal(dataView(packet.payload).getUint32(0, true), this.zOffset);
        this.pending = join(this.pending, packet.payload.slice(4));
        this.zOffset += packet.payload.length - 4;
        if (packet.command === CMD.Z_LAST) {
          const block = inflateSync(this.pending);
          assert.equal(block.length, Math.min(16384, this.expectedSize - this.received.length));
          this.received = join(this.received, block); this.pending = new Uint8Array();
        }
        break;
      case CMD.BEGIN: this.expectedSize = dataView(packet.payload).getUint32(0, true); break;
      case CMD.DATA: assert.equal(dataView(packet.payload).getUint32(0, true), this.received.length); this.received = join(this.received, packet.payload.slice(4)); break;
      case CMD.END: assert.equal(this.received.length, this.expectedSize); this.committed = true; break;
      case CMD.ABORT: this.aborted = true; break;
      case CMD.REBOOT: {
        assert.ok(this.committed); if (this.slot !== undefined && !this.rollback) this.slot ^= 1;
        const metadata = await imageMetadata(this.received); this.version = metadata.version; this.elf = metadata.elf_sha256; break;
      }
    }
    const reply = encode(packet.command | 0x80, packet.session, packet.sequence, join(u32(0), output)); this.cache.set(key, reply);
    if ([CMD.DATA, CMD.Z_LAST].includes(packet.command) && this.dropData) this.dropData = false; else this.queue.push(reply);
  }
  async read() { return this.queue.shift() ?? new Uint8Array(); }
}

test('settings read only INFO before saving, then verify the full response after reboot', async () => {
  const client = new Client({}), calls = [];
  let raw = 0x01000050;
  client.request = async (cmd, payload, timeout) => {
    calls.push(cmd);
    if (cmd === CMD.SETTINGS) raw = dataView(payload).getUint32(0, true);
    if (cmd === CMD.INFO || cmd === CMD.HELLO) return text.encode(JSON.stringify({
      product: 'RotorREC', board: 'rotorrec_esp32c3', protocol: 1, settings_raw: raw,
      telemetry_version: 1, diag_v: 1, osd_layout_version: 1
    }));
    if (cmd === CMD.OSD_LAYOUT) return join(encodeLayout(['','','','']), encodeLayout(['','','','']));
    if (cmd === CMD.TELEMETRY || cmd === CMD.DIAGNOSTICS) {
      assert.ok(timeout > 4000); return text.encode('{}');
    }
  };
  const value = await client.setSettings({led_percent: 8});
  assert.equal(decodeSettings(value.settings_raw).led_percent, 8);
  assert.deepEqual(calls, [CMD.INFO, CMD.SETTINGS, CMD.REBOOT, CMD.HELLO, CMD.TELEMETRY, CMD.DIAGNOSTICS, CMD.OSD_LAYOUT]);
});
function ttlBoard(t, readyAt) {
  let now = 0;
  t.mock.method(performance, 'now', () => now);
  const port = new Peripheral(), probes = [];
  const write = port.write.bind(port);
  port.write = async wire => {
    const packet = new Parser().feed(wire)[0];
    if (packet.command === CMD.HELLO) {
      assert.equal(packet.sequence, 0);
      if (probes.length) assert.deepEqual(wire, probes[0].wire);
      probes.push({ now, wire });
      if (now < readyAt) return;
    }
    await write(wire);
  };
  port.read = async ms => {
    if (port.queue.length) return port.queue.shift();
    now += ms;
    return new Uint8Array();
  };
  return { client: new Client(port), probes, elapsed: () => now };
}
test('direct TTL sends immediately, retries a missed HELLO quickly and then advances the sequence', async t => {
  const {client, probes, elapsed} = ttlBoard(t, 1);
  const summary = await client.helloTTL();
  assert.equal(summary.product, 'RotorREC');
  assert.equal(probes.length, 2);
  assert.equal(probes[0].now, 0);
  assert.ok(elapsed() < 500);
  assert.equal(client.sequence, 1);
  await client.info();
  assert.equal(client.sequence, 2);
  await assert.rejects(client.helloTTL(), /new USB/);
});
test('direct TTL can outwait a previous 30 second session without changing the handshake', async t => {
  const {client, elapsed} = ttlBoard(t, 30001);
  const progress = [];
  assert.equal((await client.helloTTL({progress: ms => progress.push(ms)})).protocol, 1);
  assert.equal(progress.at(-1), elapsed());
  assert.ok(elapsed() > 30000 && elapsed() < 32000);
  assert.equal(client.uncertain, false);
});
test('silent TTL connection stops at its deadline and cannot send subsequent commands', async t => {
  const {client, elapsed} = ttlBoard(t, Infinity);
  await assert.rejects(client.helloTTL(), /No reply from QuadREC/);
  assert.equal(elapsed(), 35000);
  await assert.rejects(client.request(CMD.EXIT), /outcome is unknown/);
});
test('canceling the TTL wait prevents another probe', async t => {
  const {client, probes} = ttlBoard(t, Infinity);
  assert.equal(await client.helloTTL({cancelled: () => probes.length > 0}), null);
  assert.equal(probes.length, 1);
  assert.equal(client.sequence, 0);
});
test('direct TTL does not retry write failures or a rejected HELLO', async () => {
  let attempts = 0;
  const client = new Client({write() { attempts++; throw new TimeoutError('Serial write timed out.'); }});
  await assert.rejects(client.helloTTL(), /Serial write/);
  assert.equal(attempts, 1);
  client.port = {write() { attempts++; }, read() { return encode(CMD.HELLO | 128, client.session, 0, u32(0x103)); }};
  await assert.rejects(client.helloTTL(), /rejected command/);
  assert.equal(attempts, 2);
});
test('lost boot HELLO backs off without repeating the write or changing session', async () => {
  const client = new Client({}), probes = [];
  client.request = async (command, payload, timeout, retries) => {
    assert.equal(command, CMD.HELLO); assert.equal(retries, 1);
    probes.push([timeout, client.session, client.sequence]);
    if (probes.length < 9) throw new TimeoutError('booting');
    return text.encode(JSON.stringify({product: 'RotorREC', board: 'rotorrec_esp32c3', protocol: 1, camera: 3}));
  };
  await client.waitForBoot({camera: 3});
  assert.deepEqual(probes, [250, 250, 500, 1000, 1000, 1000, 1200, 5000, 5000].map(ms => [ms, client.session, 0]));
});
test('optional pilot diagnostics preserve past STOP and REC after a newer request', async () => {
  const client = new Client({}), calls = [];
  const diag = {wait: 'Waiting for a Betaflight status reply', sample_age_s: 2,
    stop: 'Standby confirmed', stop_age_s: 31, blocked: '!INT FULL', blocked_age_s: 9,
    rec_age_s: 33, retry_age_s: null, nano_0280: {at_17: '0001AABB', at_29: 'FFFF0102'}};
  client.request = async cmd => {
    calls.push(cmd);
    return text.encode(JSON.stringify(cmd === CMD.TELEMETRY ? {history: {request: 1, request_age_s: 4}} :
      cmd === CMD.DIAGNOSTICS ? diag : {product: 'RotorREC', protocol: 1, board: 'rotorrec_esp32c3',
        telemetry_version: 1, diag_v: 1}));
  };
  const value = await client.info();
  assert.deepEqual(calls, [CMD.INFO, CMD.TELEMETRY, 24]);
  const rows = Object.fromEntries(controlHistory(value));
  assert.equal(rows['Last request'], 'Start · 4 s ago');
  assert.equal(rows['Last stop request'], 'Standby confirmed · 31 s ago');
  assert.equal(rows['Last blocked start'], '!INT FULL · 9 s ago');
  assert.equal(rows['Last confirmed REC'], 'Camera reported recording · 33 s ago');
  assert.equal(rows['Last start retry'], 'No sample');
  assert.match(rows['Nano 02/80'], /0001AABB.*FFFF0102/);
  assert.match(rows['Before setup'], /Betaflight status reply · 2 s ago/);
});

test('telemetry uses its own bounded reply and older firmware needs no extra request', async () => {
  const client = new Client({}), calls = [];
  client.request = async command => {
    calls.push(command);
    return text.encode(JSON.stringify(command === CMD.TELEMETRY ? { record_time: 70000, remain_time: null, warnings: 3 } :
      { product: 'RotorREC', protocol: 1, board: 'rotorrec_esp32c3', telemetry_version: 1 }));
  };
  const value = await client.info(true);
  assert.deepEqual(calls, [CMD.HELLO, CMD.TELEMETRY]);
  assert.equal(value.telemetry.record_time, 70000); assert.equal(value.telemetry.remain_time, null);
  const old = new Client(new Peripheral());
  assert.equal((await old.info()).telemetry, undefined);
});
function fastClient(port) {
  const client = new Client(port), request = client.request.bind(client);
  client.request = (cmd, payload, timeout, retries) => request(cmd, payload, 3, retries ?? 3); return client;
}
test('Mini R4 image is accepted only for the matching C3 board', async () => {
  const app = image();
  app.set(text.encode('rotorrec_c3_mini_r4'), 80);
  const metadata = await imageMetadata(app);
  assert.equal(metadata.board, 'rotorrec_c3_mini_r4');
  const port = new Peripheral(), client = fastClient(port);
  await assert.rejects(client.update({ metadata, image: app }), /board/);
  assert.ok(port.requests.every(w => new Parser().feed(w)[0].command !== CMD.BEGIN));
});
test('real update flow retransmits exact lost-ACK chunk, writes once, verifies boot fingerprint', async () => {
  const app = image(), metadata = await imageMetadata(app), port = new Peripheral(), client = fastClient(port), progress = [];
  await client.info(true); const status = await client.update({ metadata, image: app }, p => progress.push(p.phase));
  assert.deepEqual(port.received, app); assert.equal(status.elf_sha256, metadata.elf_sha256); assert.ok(progress.includes('verify'));
  const packets = port.requests.map(w => new Parser().feed(w)[0]); const chunks = packets.filter(p => p.command === CMD.DATA);
  assert.equal(chunks.length, 3); assert.equal(chunks[0].sequence, chunks[1].sequence); assert.equal(port.aborted, undefined);
});
test('local HTTP SHA-256 fallback matches independent native hashes at padding and image boundaries', async () => {
  for (const length of [0, 1, 55, 56, 63, 64, 65, 127, 128, 1536, 0x410000]) {
    const bytes = randomBytes(length), expected = createHash('sha256').update(bytes).digest('hex');
    assert.equal(Buffer.from(sha256Fallback(bytes)).toString('hex'), expected);
  }
  const original = Object.getOwnPropertyDescriptor(globalThis, 'crypto');
  try {
    Object.defineProperty(globalThis, 'crypto', {value: {}, configurable: true});
    assert.equal(Buffer.from(await sha256(text.encode('abc'))).toString('hex'), 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');
  } finally { Object.defineProperty(globalThis, 'crypto', original); }
  assert.throws(() => sha256Fallback(new Uint8Array(0x410001)));
});
function wifiClock(t) {
  let now = 0;
  t.mock.method(performance, 'now', () => now);
  t.mock.method(globalThis, 'setTimeout', (callback, delay) => {
    now += delay;
    queueMicrotask(callback);
  });
  return () => now;
}
test('HTTP session conflict returns immediately and never sends an EXIT for the disputed session', async t => {
  const elapsed = wifiClock(t), posts = [];
  const client = new Client(new HttpTransport(async (url, options) => {
    if (url === '/session') return Response.json({token: 'a'.repeat(32)});
    posts.push(options.body);
    return new Response('Session unavailable', {status: 409});
  }));
  await assert.rejects(client.info(true), /Wi-Fi session.*30 seconds/);
  assert.equal(elapsed(), 0);
  assert.equal(client.sequence, 0);
  assert.equal(client.uncertain, true);
  await assert.rejects(client.request(CMD.EXIT), /outcome is unknown/);
  assert.equal(posts.length, 1);
});
test('HTTP renews a rejected token just once, within the same timeout and without waiting for serial data', async t => {
  const elapsed = wifiClock(t);
  for (const denyAgain of [false, true]) {
    const posts = [], tokens = [], signals = [];
    const client = new Client(new HttpTransport(async (url, options) => {
      signals.push(options.signal);
      if (url === '/session') return Response.json({token: (posts.length ? 'b' : 'a').repeat(32)});
      posts.push(options.body);
      tokens.push(options.headers['X-RotorREC']);
      if (denyAgain || posts.length === 1) return new Response('', {status: 403});
      return new Response(encode(CMD.INFO | 128, client.session, 0, u32(0)));
    }));
    if (denyAgain) await assert.rejects(client.request(CMD.INFO), /Wi-Fi.*rejected/);
    else await client.request(CMD.INFO);
    assert.deepEqual(tokens, ['a'.repeat(32), 'b'.repeat(32)]);
    assert.deepEqual(posts[0], posts[1]);
    assert.equal(new Set(signals).size, 1);
    assert.equal(elapsed(), 0);
    assert.equal(client.sequence, denyAgain ? 0 : 1);
  }
});
test('HTTP persistent rejection stops boot verification after one token refresh', async t => {
  const elapsed = wifiClock(t);
  let posts = 0;
  const client = new Client(new HttpTransport(async url => {
    if (url === '/session') return Response.json({token: 'a'.repeat(32)});
    posts++;
    return new Response('', {status: 403});
  }));
  await assert.rejects(client.waitForBoot(), /Wi-Fi.*rejected/);
  assert.equal(posts, 2);
  assert.equal(elapsed(), 0);
});
test('HTTP session lost during boot verification checks the next image for rollback', async t => {
  wifiClock(t);
  const probes = [];
  const client = new Client(new HttpTransport(async (url, options) => {
    if (url === '/session') return Response.json({token: 'a'.repeat(32)});
    const {command, session, sequence} = new Parser().feed(options.body)[0];
    probes.push({command, session});
    if (command === CMD.INFO) return new Response('', {status: 409});
    const pending = probes.length === 1;
    const info = {product: 'RotorREC', protocol: 1, board: 'rotorrec_esp32c3',
      pending_verify: Number(pending), elf_sha256: pending ? 'new' : 'old'};
    return new Response(encode(command | 128, session, sequence, join(u32(0), text.encode(JSON.stringify(info)))));
  }));
  await assert.rejects(client.waitForBoot({elf_sha256: 'new'}), /elf_sha256/);
  assert.deepEqual(probes.map(p => p.command), [CMD.HELLO, CMD.INFO, CMD.HELLO]);
  assert.notEqual(probes[0].session, probes[2].session);
});
test('HTTP request timeouts consume one budget per attempt with no extra read or backoff', async t => {
  const elapsed = wifiClock(t), budgets = [];
  t.mock.method(AbortSignal, 'timeout', ms => { budgets.push(ms); return {ms}; });
  const client = new Client(new HttpTransport(async (url, options) => {
    if (url === '/session') return Response.json({token: 'a'.repeat(32)});
    await new Promise(resolve => setTimeout(resolve, options.signal.ms));
    throw new DOMException('Timeout', 'TimeoutError');
  }));
  await assert.rejects(client.request(CMD.INFO, undefined, 1250), /Wi-Fi.*unconfirmed/);
  assert.deepEqual(budgets, [1250, 1250, 1250]);
  assert.equal(elapsed(), 3750);
});
test('HTTP retries transient failures with a pause and the identical packet, then leaves the outcome unknown', async t => {
  const elapsed = wifiClock(t);
  for (const status of [503, 0, 200]) {
    const posts = [], times = [];
    const client = new Client(new HttpTransport(async (url, options) => {
      if (url === '/session') return Response.json({token: 'a'.repeat(32)});
      posts.push(options.body); times.push(elapsed());
      if (!status) throw new TypeError('network unavailable');
      return new Response('No complete packet', {status});
    }));
    await assert.rejects(client.request(CMD.SETTINGS, u32(0x01000050)), /Wi-Fi.*unconfirmed/);
    assert.equal(posts.length, 3);
    assert.deepEqual(posts[0], posts[1]); assert.deepEqual(posts[1], posts[2]);
    assert.ok(times[0] < times[1] && times[1] < times[2]);
    assert.ok(elapsed() - times[0] < 2000);
    assert.equal(client.sequence, 0);
    assert.equal(client.uncertain, true);
  }
});
test('HTTP lost END waits across a session conflict and restart, verifying with a fresh HELLO only', async t => {
  const elapsed = wifiClock(t), peripheral = new Peripheral(), app = image(), metadata = await imageMetadata(app);
  const ends = [], probes = [], commands = [];
  peripheral.dropData = false;
  const client = new Client(new HttpTransport(async (url, options) => {
    if (url === '/session') return Response.json({token: 'a'.repeat(32)});
    const packet = new Parser().feed(options.body)[0];
    commands.push(packet.command);
    if (packet.command === CMD.HELLO) {
      probes.push({time: elapsed(), wire: options.body});
      if (probes.length === 1) return new Response('', {status: 409});
      if (probes.length === 2) return new Response('', {status: 503});
      peripheral.version = metadata.version; peripheral.elf = metadata.elf_sha256;
    }
    await peripheral.write(options.body);
    const response = peripheral.queue.shift();
    if (packet.command === CMD.END) {
      ends.push(options.body);
      throw new TypeError('lost after commit');
    }
    return new Response(response);
  }));
  assert.equal((await client.update({metadata, image: app})).elf_sha256, metadata.elf_sha256);
  assert.equal(ends.length, 3);
  assert.deepEqual(ends[0], ends[1]); assert.deepEqual(ends[1], ends[2]);
  assert.ok(!commands.includes(CMD.ABORT) && !commands.includes(CMD.REBOOT));
  assert.equal(probes.length, 3);
  assert.ok(probes[0].time < probes[1].time && probes[1].time < probes[2].time);
  assert.deepEqual(probes[0].wire, probes[2].wire);
  assert.notEqual(new Parser().feed(ends[0])[0].session, new Parser().feed(probes[0].wire)[0].session);
});
test('HTTP update handles lost responses, token renewal, fingerprint verification and cancellation', async () => {
  for (const cancel of [false, true]) {
    const peripheral = new Peripheral(); let token = 'a'.repeat(32), sessions = 0, denied = 0;
    const transport = new HttpTransport(async (url, options) => {
      if (url === '/session') { sessions++; return Response.json({token}); }
      assert.equal(url, '/api');
      if (options.headers['X-RotorREC'] !== token) { denied++; return new Response('', {status: 403}); }
      const packet = new Parser().feed(options.body)[0];
      await peripheral.write(options.body);
      const response = peripheral.queue.shift();
      if (packet.command === CMD.REBOOT) token = 'b'.repeat(32);
      if (!response) throw new TypeError('lost HTTP response after device applied command');
      return new Response(response);
    });
    await transport.open(); const client = fastClient(transport), app = image();
    const pkg = {image: app, metadata: await imageMetadata(app)}; let requestedCancel = false;
    if (cancel) {
      await assert.rejects(client.update(pkg, () => { requestedCancel = true; }, () => requestedCancel), /Update canceled/);
      assert.equal(peripheral.aborted, true); assert.equal(peripheral.committed, false);
    } else {
      const value = await client.update(pkg);
      assert.deepEqual(peripheral.received, app); assert.equal(value.elf_sha256, pkg.metadata.elf_sha256);
      assert.ok(sessions >= 3 && denied === 1);
      const chunks = peripheral.requests.filter(w => new Parser().feed(w)[0].command === CMD.DATA);
      assert.deepEqual(chunks[0], chunks[1]);
    }
    await transport.close(); await assert.rejects(transport.write(u32(0)), /closed/);
  }
});
test('cancellation aborts before commit and a board mismatch blocks BEGIN', async () => {
  const app = image(), metadata = await imageMetadata(app), port = new Peripheral(), client = fastClient(port); let cancel = false;
  await assert.rejects(client.update({ metadata, image: app }, () => { cancel = true; }, () => cancel), /Update canceled/);
  assert.equal(port.aborted, true); assert.equal(port.committed, false);
  const other = new Peripheral(), c = fastClient(other);
  await assert.rejects(c.update({ metadata: { ...metadata, board: 'rotorrec_esp32c6' }, image: app }), /board/);
  assert.equal(other.requests.some(w => new Parser().feed(w)[0].command === CMD.BEGIN), false);
});
test('lost END replies recover with fresh HELLO only, never ABORT or old-session REBOOT', async () => {
  const app = image(), metadata = await imageMetadata(app), port = new Peripheral(), client = fastClient(port);
  const originalWrite = port.write.bind(port); let endSession;
  port.write = async wire => {
    const p = new Parser().feed(wire)[0];
    if (endSession && p.command === CMD.HELLO && p.session !== endSession) { port.version = metadata.version; port.elf = metadata.elf_sha256; }
    await originalWrite(wire);
    if (p.command === CMD.END) { endSession = p.session; port.queue = []; }
  };
  const status = await client.update({ metadata, image: app }); assert.equal(status.elf_sha256, metadata.elf_sha256);
  const commands = port.requests.map(w => new Parser().feed(w)[0].command); assert.ok(!commands.includes(CMD.ABORT)); assert.ok(!commands.includes(CMD.REBOOT));
});
test('restart rejects an unexpected fingerprint for the same version and timeout prevents sequence reuse', async () => {
  const port = new Peripheral(), client = fastClient(port); port.committed = true; port.received = image();
  await assert.rejects(client.reboot({ version: '1.2.0', elf_sha256: 'wrong' }), /elf_sha256/);
  const silent = fastClient({ write: async () => {}, read: async () => new Uint8Array() });
  await assert.rejects(silent.request(CMD.HELLO), TimeoutError); await assert.rejects(silent.request(CMD.ABORT), /outcome is unknown/);
});
test('Nano selection rejects a reboot that falls back to Action 2', async () => {
  const client = new Client({});
  client.info = async () => ({ camera: 2, nano_capable: 1 });
  await assert.rejects(client.waitForBoot({ camera: 4 }), /camera/);
});
test('pending-image crash requires a fresh HELLO and detects rollback', async () => {
  const client = new Client({}), calls = []; let stage = 0, pendingSession;
  client.info = async hello => {
    calls.push(hello);
    if (stage++ === 0) { assert.equal(hello, true); pendingSession = client.session; client.sequence = 1; return { pending_verify: 1 }; }
    if (stage === 2) { assert.equal(hello, false); throw new TimeoutError('reset during pending verify'); }
    assert.equal(hello, true); assert.notEqual(client.session, pendingSession); return { pending_verify: 0, elf_sha256: 'old' };
  };
  await assert.rejects(client.waitForBoot({ elf_sha256: 'new' }), /elf_sha256/); assert.deepEqual(calls, [true, false, true]);
});
test('Web Serial reports an idle reader failure after a rate change, never a requested close', async () => {
  let controller, lost = 0;
  const port = {
    async open() {
      this.readable = new ReadableStream({start(c) { controller = c; }});
      this.writable = new WritableStream();
    },
    async setSignals() {}, async close() {},
  };
  const serial = new SerialTransport(port);
  serial.onDisconnect = () => lost++;
  await serial.open();
  await serial.reopen(921600);
  assert.equal(lost, 0);
  controller.error(new Error('device gone'));
  await serial.pump;
  assert.equal(lost, 1);
  await assert.rejects(serial.read(), /device gone/);
  await serial.close();
  assert.equal(lost, 1);
});
test('USB disconnect stops I/O even if native reader cancellation stalls', async () => {
  const canceled = Promise.withResolvers();
  const port = {
    readable: new ReadableStream({ cancel() { return canceled.promise; } }),
    writable: new WritableStream(),
    async open() {}, async setSignals() {}, async close() {},
  };
  const serial = new SerialTransport(port);
  await serial.open();
  const read = serial.read(5000);
  serial.disconnected();
  assert.equal((await read).length, 0);
  await assert.rejects(serial.write(u32(0)), /USB disconnected/);
  const cleanup = serial.close();
  try {
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(port.readable.locked, false);
    assert.equal(port.writable.locked, false);
  } finally {
    canceled.resolve(); await cleanup;
  }
});
test('a stalled Web Serial write cannot block cleanup or be mistaken for a lost reply', async t => {
  const stalled = Promise.withResolvers();
  const portClosed = Promise.withResolvers();
  let writes = 0, closes = 0;
  const port = {
    readable: new ReadableStream(),
    writable: new WritableStream({write() { writes++; return stalled.promise; }}),
    async open() {}, async setSignals() {},
    close() { closes++; return portClosed.promise; },
  };
  const serial = new SerialTransport(port);
  await serial.open();
  t.mock.timers.enable({apis: ['setTimeout']});
  const writing = serial.write(u32(0));
  t.mock.timers.tick(3000);
  await assert.rejects(writing, /Serial write timed out/);
  const cleanup = serial.close();
  try {
    // A native write can hold both abort() and port.close() pending indefinitely.
    const done = await Promise.race([cleanup.then(() => true), new Promise(resolve => setImmediate(() => resolve(false)))]);
    assert.ok(done, 'cleanup waited for the stalled writer');
    assert.equal(port.readable.locked, false);
    assert.equal(port.writable.locked, false);
    assert.equal(closes, 1);
    assert.equal(serial.error instanceof TimeoutError, false);
    await assert.rejects(new Client(serial).requestReboot(), /Serial write timed out/);
    assert.equal(writes, 1);
  } finally {
    stalled.resolve(); portClosed.resolve(); await cleanup;
  }
});
test('Web Serial reader timeout leaves one pump, releases locks on close', async () => {
  let controller, closed = false;
  const port = { readable: new ReadableStream({ start(c) { controller = c; } }), writable: new WritableStream(),
    open: async options => assert.equal(options.baudRate, 115200), setSignals: async value => assert.equal(value.dataTerminalReady, false), close: async () => { closed = true; } };
  const serial = new SerialTransport(port); await serial.open(); assert.equal((await serial.read(2)).length, 0);
  const pending = serial.read(100); controller.enqueue(Uint8Array.of(1, 2, 3)); assert.deepEqual(await pending, Uint8Array.of(1, 2, 3));
  await serial.close(); assert.equal(port.readable.locked, false); assert.equal(port.writable.locked, false); assert.equal(closed, true);
});

function usbDevice() {
  const port = new Peripheral();
  port.fast = 1; port.slot = 0; port.dynamicBaud = true; port.baudRate = 115200; port.opens = [];
  port.reopen = async rate => { port.opens.push(rate); port.baudRate = rate; };
  port.commands = () => port.requests.map(w => new Parser().feed(w)[0].command);
  return port;
}
test('compressed OTA handles multiple blocks, random data, a short tail and duplicate last packet', async () => {
  const app = new Uint8Array(40111); app.set(image()); app.set(randomBytes(18000), 2000);
  const metadata = await imageMetadata(app), port = usbDevice(), progress = [];
  port.elf = metadata.elf_sha256;
  const status = await fastClient(port).update({ metadata, image: app }, p => progress.push(p));
  assert.equal(status.ota_slot, 1);
  assert.deepEqual(port.received, app);
  assert.deepEqual(port.opens, [921600,115200]);
  assert.ok(port.zOffset < app.length && port.commands().includes(CMD.Z_DATA));
  assert.equal(port.commands().filter(c => c === CMD.Z_LAST).length, 4);
  assert.deepEqual(progress.filter(p => p.phase === 'transfer').map(p => p.sent), [16384,32768,40111]);
  assert.equal(progress.at(-1).compressed, true);
});
test('firmware capability, fixed passthrough and compatibility override select the correct wire format', async () => {
  const app = image(), pkg = { image: app, metadata: await imageMetadata(app) };
  for (const options of [{fast: undefined}, {standardOnly:true}, {dynamicBaud:false}]) {
    const port = Object.assign(usbDevice(), options);
    await fastClient(port).update(pkg);
    assert.deepEqual(port.opens, []);
    assert.equal(port.commands().includes(CMD.Z_BEGIN), options.dynamicBaud === false);
    assert.deepEqual(port.received, app);
  }
});
test('a failed speed probe replays only that query at normal speed before erasing', async () => {
  const app = image(), port = usbDevice(), write = port.write.bind(port);
  port.write = async wire => {
    await write(wire);
    if (wire[5] === CMD.OTA_PROBE && port.baudRate === 921600) port.queue = [];
    if (wire[5] === CMD.Z_BEGIN) assert.equal(port.baudRate, 115200);
  };
  await fastClient(port).update({image:app, metadata:await imageMetadata(app)});
  assert.deepEqual(port.opens, [921600,115200]);
  const probes = port.requests.filter(w => w[5] === CMD.OTA_PROBE);
  assert.equal(probes.length,4);
  assert.deepEqual(probes[0], probes[3]);
  assert.deepEqual(port.received,app);
});
test('compressed cancellation restores line speed, and identical-image rollback fails slot verification', async () => {
  const app = image(), pkg = {image:app, metadata:await imageMetadata(app)};
  const port = usbDevice(); let cancel = false;
  await assert.rejects(fastClient(port).update(pkg, p => { cancel = p.phase === 'transfer'; }, () => cancel), /canceled/);
  assert.ok(port.aborted && !port.committed && port.rate === 115200);
  assert.deepEqual(port.opens,[921600,115200]);
  const rollback = usbDevice();
  rollback.elf = pkg.metadata.elf_sha256; rollback.rollback = true;
  await assert.rejects(fastClient(rollback).update(pkg), /ota_slot/);
  assert.ok(!rollback.aborted);
});
