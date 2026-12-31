import { Client, CMD, DeviceError, TimeoutError, decodeSettings, decodeControl, savedSettings, savedControl, hasWakePeer, supportsDirection,
  enterPassthrough, loadPackage, sleep, updateProblem } from './protocol.mjs';
import { modes, pairingBlock, sampleLayout, settingsPolicy, osdFields, supportsField, controlHistory, action2Link, pairingFailure } from './setup.mjs';
import { SerialTransport } from './serial.mjs';
import { HttpTransport } from './http.mjs';

const $ = id => document.getElementById(id);
const ACTION2 = 2, NANO = 4;
const profileWarning = 'Could not save this camera. Check storage and pair again. After restart, verify which camera reconnects.';
const links = [...document.querySelectorAll('nav a')];
const phases = ['Starting', 'Idle', 'Searching for camera', 'Awaiting confirmation', 'Connecting to Action 2', 'Confirm pairing on camera', 'Waiting for camera status', 'Connected', 'Reconnecting', 'Camera not found', 'Unsupported camera services', 'Pairing rejected', 'Status subscription failed', 'Link Pause'];
let transport = null, client = null, current = null, pkg = null, busy = false, flashing = false, cancelRequested = false, poll = null;
let lastActivity = Date.now(), updating = false, reading = null;
let firmwarePanel;
const wifiPage = location.hostname === '192.168.4.1' || new URLSearchParams(location.search).get('transport') === 'wifi';
const supported = wifiPage || (window.isSecureContext && 'serial' in navigator);
const viaTTL = () => !wifiPage && $('expert').checked;
for (let n = 1; n <= 10; n++) $('uart').add(new Option('UART' + n, String(n)));

// Keep the controls mounted so navigation never discards an unsaved draft.
function showPage() {
  const target = $(location.hash.slice(1));
  const section = target?.closest('main > section');
  const page = links.find(a => a.hash === '#' + section?.id) ?? links[0];
  for (const link of links) {
    $(link.hash.slice(1)).hidden = link !== page;
    if (link === page) link.setAttribute('aria-current', 'page');
    else link.removeAttribute('aria-current');
  }
  if (target instanceof HTMLDetailsElement) target.open = true;
  if (!busy) hideSuccess();
  renderControls();
  if (target instanceof HTMLDetailsElement && target.offsetParent) target.scrollIntoView({block: 'start'});
  else window.scrollTo(0, 0);
}
window.addEventListener('hashchange', showPage);
document.querySelector('.skip').addEventListener('click', event => {
  event.preventDefault();
  $('main').focus();
});

function log(message) {
  const line = `[${new Date().toLocaleTimeString('en-GB')}] ${message}`;
  $('log').textContent = ($('log').textContent + line + '\n').split('\n').slice(-160).join('\n');
  $('log').scrollTop = $('log').scrollHeight;
}
function result(message, type = '') {
  $('result').hidden = false;
  $('result').textContent = message;
  $('result').className = type;
  log(message);
}
function hideSuccess() {
  if ($('result').classList.contains('success')) $('result').hidden = true;
}

const presets = new Map([
  ['Default', ''], ['Status', '{state}'], ['Battery', '{battery}'], ['Elapsed', '{elapsed}'],
  ['Time left', '{remaining}'], ['Battery + time', '{battery} {remaining}'],
  ['Video format', '{format}'], ['Free space', '{space}'], ['Camera mode', '{mode}'], ['Custom', null],
]);
const layoutInputs = Array.from({ length: 4 }, (_, i) => $('layout-' + i));
layoutInputs.forEach((input, i) => {
  const preset = $('preset-' + i);
  const replace = document.createElement('optgroup'), insert = document.createElement('optgroup');
  replace.label = 'Replace line'; insert.label = 'Insert at cursor';
  for (const name of presets.keys()) replace.append(new Option(name));
  for (const [name, label] of Object.entries(osdFields)) insert.append(new Option(label, '{' + name + '}'));
  preset.append(replace, insert);
  preset.onchange = () => {
    if (preset.value.startsWith('{')) {
      const next = input.value.slice(0, input.selectionStart) + preset.value + input.value.slice(input.selectionEnd);
      if (next.length <= input.maxLength) input.setRangeText(preset.value, input.selectionStart, input.selectionEnd, 'end');
      input.focus();
      editLayout();
      if (next.length > input.maxLength) $('clip-hint').textContent = 'Line ' + (i + 1) + ' is full. Shorten it before inserting this field.';
      return;
    }
    const value = presets.get(preset.value);
    if (value === null) { input.focus(); input.select(); return; }
    input.value = value;
    editLayout();
  };
  input.oninput = editLayout;
});
$('scenario').onchange = renderLayout;
for (const button of $('line-buttons').children) button.onclick = () => {
  $('osd').value = button.dataset.count;
  editLayout();
};

function editLayout() {
  hideSuccess();
  renderLayout();
}
function layoutChanges() {
  if (current?.osd_layout_version !== 1) return {changed: false, restart: false};
  const active = current.settings_raw === undefined ? null : decodeSettings(current.settings_raw).osd_lines;
  const saved = active && savedSettings(current).osd_lines;
  const changed = (saved !== null && Number($('osd').value) !== saved) ||
    layoutInputs.some((input, i) => input.value !== current.saved_osd_layout[i]);
  const restart = active !== saved || current.osd_layout.some((line, i) => line !== current.saved_osd_layout[i]);
  return {active, changed, restart};
}
function renderLayout() {
  const count = Number($('osd').value);
  for (const button of $('line-buttons').children)
    button.setAttribute('aria-pressed', String(button.dataset.count === $('osd').value));
  const camera = Number($('camera').value), extended = current?.action2_controls === 1;
  const preview = sampleLayout(layoutInputs.map(field => field.value), count, camera, extended, $('scenario').value);
  const notes = [];
  preview.forEach(({error, overflow, protectedLine, unsupported}, i) => {
    const field = layoutInputs[i];
    field.parentElement.hidden = i >= count && !error;
    field.setCustomValidity(error || '');
    const preset = $('preset-' + i);
    for (const option of preset.options) {
      const token = presets.get(option.value) ?? option.value;
      if (/^\{[a-z_]+\}$/.test(token)) option.disabled = !supportsField(token.slice(1, -1), camera, extended);
    }
    preset.value = [...presets].find(([, value]) => value === field.value)?.[0] ?? 'Custom';
    if (error) notes.push('Line ' + (i + 1) + ' · ' + error);
    else if (i < count) {
      if (protectedLine) notes.push('Line 1 is reserved for this alert.');
      if (overflow) notes.push('Line ' + (i + 1) + ' exceeds 16 characters. Hidden “' + overflow + '”');
      if (unsupported.length) notes.push('Line ' + (i + 1) + ' · Unavailable on this camera ' + unsupported.join(' '));
    }
  });
  setText('osd-preview', preview.slice(0, count).map(row => row.text ?? 'Invalid field').join('\n'));
  setText('clip-hint', notes.join('\n'));
  const {active, changed, restart} = layoutChanges();
  $('save-layout').disabled = $('layout-controls').disabled || !!current?.camera_busy || (!changed && !restart);
  setText('layout-state', (active ? 'On module · ' + active + ' lines / Preview · ' + count + ' lines.' : '') +
    (changed ? ' Unsaved changes.' : restart ? ' Restart to apply saved layout.' : ''));
  setText('lines-hint', current?.osd_layout_version === 1 ? '' : 'Position Custom Messages 1–' + count + ' in Betaflight.');
}

function policy() {
  return settingsPolicy(current, Number($('camera').value), Number($('record-mode').value), $('auto-stop').checked);
}
function switchConflict(options) {
  if (current?.settings_raw === undefined) return '';
  // A hidden HiLight selector is not part of the write. Its saved USER is still reserved.
  const tag = options.tag ? Number($('hilight-user').value) : savedSettings(current).hilight_user;
  return tag + 39 === Number($('user').value) ?
    'USER' + tag + ' is reserved for GoPro HiLight. Choose a different USER for recording.' : '';
}
function showField(id, visible) {
  $(id).closest('label').hidden = !visible;
  $(id).disabled = !visible;
}
const boards = {
  rotorrec_esp32c3: ['ESP32-C3-Zero', 0, 1],
  rotorrec_esp32c6: ['ESP32-C6-LCD-1.47', 18, 19],
  rotorrec_c3_mini_r1: ['C3 Mini R1', 21, 20],
  rotorrec_c3_mini_r4: ['QuadREC Mini C3', 21, 20],
};
const cameraNames = ['', 'DJI R SDK', 'DJI Action 2', 'GoPro', 'DJI Osmo Nano'];
const cameraNotes = ['', 'Action 4, Action 5 Pro, Action 6 and Osmo 360.', 'Wake Action 2 manually.',
  'Open GoPro over Bluetooth LE.', 'Experimental · Wake Osmo Nano manually.'];

function setCameraPanel(open) {
  $('camera-panel').hidden = !open;
  $('camera-toggle').setAttribute('aria-expanded', String(open));
}
$('camera-toggle').onclick = () => {
  setCameraPanel($('camera-panel').hidden);
  renderControls();
};
$('theme').onclick = () => {
  const dark = getComputedStyle(document.documentElement).colorScheme !== 'dark';
  document.documentElement.dataset.theme = dark ? 'dark' : 'light';
  $('theme').setAttribute('aria-pressed', String(dark));
};
$('theme').setAttribute('aria-pressed', String(matchMedia('(prefers-color-scheme: dark)').matches));

function wiringPreview() {
  const [name, tx, rx] = boards[current.board];
  const reversed = $('uart-direction').value === '2';
  setText('pin-board', name);
  setText('pin-tx', 'TX · GPIO' + (reversed ? rx : tx));
  setText('pin-rx', 'RX · GPIO' + (reversed ? tx : rx));
}

function setText(id, text) {
  const node = $(id);
  if (node.textContent !== text) node.textContent = text;
}
function updateRows(id, rows) {
  const list = $(id);
  let i = 0;
  for (const row of rows) {
    for (const value of row) {
      const node = list.children[i] ?? document.createElement(i % 2 ? 'dd' : 'dt');
      if (node.textContent !== String(value)) node.textContent = value;
      if (!node.parentNode) list.append(node);
      i++;
    }
  }
  while (list.children.length > i) list.lastElementChild.remove();
}
function metric(id, number, unit, minutes) {
  const node = $(id);
  const suffix = minutes == null ? '' : ' ' + minutes + ' min';
  if (node.textContent === (number == null ? 'Unknown' : number + ' ' + unit + suffix)) return;
  node.classList.toggle('unknown', number == null);
  if (number == null) { node.textContent = 'Unknown'; return; }
  const label = document.createElement('span');
  label.textContent = ' ' + unit;
  node.replaceChildren(String(number), label);
  if (minutes != null) {
    const min = document.createElement('span');
    min.textContent = ' min';
    node.append(' ' + minutes, min);
  }
}

function overview(value) {
  const wifi = !!value.wifi_active, t = value.telemetry;
  const settings = value.settings_raw !== undefined ? decodeSettings(value.settings_raw) : null;
  const mode = value.control_raw === undefined ? 0 : decodeControl(value.control_raw).record_mode;
  const user = settings ? 'USER' + (settings.user_mode_id - 39) : 'Unknown';
  setText('trigger', [user, 'ARM', user, 'ARM + ' + user, 'Monitor only'][mode]);
  setText('trigger-info', ['Recording switch', 'Automatic', 'Button', 'Combi', 'Radio control off'][mode]);
  setText('line-count', settings ? settings.osd_lines + ' lines' : 'Unknown');
  setText('board', boards[value.board][0]);
  setText('port-name', wifi ? 'UART paused' : viaTTL() ? 'USB–TTL · 115200 baud' :
    ($('direct').checked || !$('uart').value ? 'Passthrough' : 'UART ' + $('uart').value) + ' · 115200 baud');
  setText('camera-name', wifi ? 'Wi-Fi setup' : cameraNames[value.camera] || 'Camera');
  const link = action2Link(value);
  setText('camera-protocol', wifi ? 'Camera and FC paused' : value.camera === 3 ? 'Open GoPro · Bluetooth LE' :
    ['Bluetooth LE', link?.role, link?.signal].filter(Boolean).join(' · '));
  $('link-details').hidden = !link;
  updateRows('link-snapshot', link?.rows ?? []);
  $('live').classList.toggle('maintenance', wifi);
  $('telemetry').hidden = $('readings').hidden = $('pair').hidden = wifi;
  const normal = value.phase === 7 && value.recording_valid && !value.command_pending && !value.saving &&
    !value.record_result && !value.stop_delay_remaining && !t?.starting;
  const ready = normal && !value.recording && !t?.warnings && !t?.storage_block;
  const phaseClass = wifi || ready ? 'ready' : (value.recording || t?.storage_block ? 'attention' : '');
  if ($('phase').className !== phaseClass) $('phase').className = phaseClass;
  const phase = value.profile_save_error && value.phase === 11 ? 'Profile not saved' :
    value.camera === NANO && value.phase === 4 ? 'Connecting to Osmo Nano' : phases[value.phase] ?? 'Unknown state';
  setText('phase', wifi ? 'Module connected' : !normal ? phase :
    value.recording ? 'Recording' : t?.storage_block ? 'Storage blocked' : 'Connected');
  $('device-status').hidden = wifi || !!normal;
  $('camera-warnings').hidden = wifi;
  metric('battery', value.battery_valid ? value.battery : null, '%');
  const mb = t?.remain_capacity, seconds = t?.remain_time;
  if (mb >= 1000) metric('free-space', (mb / 1000).toFixed(1), 'GB');
  else metric('free-space', mb, 'MB');
  if (seconds >= 3600) metric('time-left', Math.floor(seconds / 3600), 'h', Math.floor(seconds / 60) % 60);
  else if (seconds >= 60) metric('time-left', Math.floor(seconds / 60), 'min');
  else metric('time-left', seconds, 's');
  wiringPreview();
}

const directions = ['Auto', 'Standard', 'Reversed'];
function recordingTestState(c) {
  const recording = c.recording === 1;
  const starting = c.record_result === 1 || c.telemetry?.starting;
  const stopping = c.record_result === 2;
  const waiting = starting || stopping || c.command_pending;
  const known = c.phase === 7 && c.recording_valid && [0, 1].includes(c.recording) && c.record_result !== 5;
  const wifi = wifiPage || c.wifi_active;
  const state = wifi ? 'Bluetooth paused' : c.link_paused ? 'Link paused' :
    c.phase !== 7 ? $('phase').textContent : c.saving ? 'Saving clip…' : !known ? 'Status unavailable' :
    starting ? 'Starting…' : stopping ? 'Stopping…' : recording ? 'Recording' : 'Standby';
  const block = wifi ? 'Exit Wi-Fi and connect via FC USB to test recording.' :
    c.rec_test === undefined ? 'This firmware does not support recording tests.' :
    c.reset_pending || c.updating ? 'Finish the reset or update first.' :
    c.link_paused || c.phase === 13 || (!recording && c.saved_settings_raw !== undefined && savedSettings(c).link_paused) ?
      'Turn off Link Pause below, then save and restart.' :
    c.phase !== 7 ? 'Wake the camera or pair it on Device.' :
    c.saving ? 'Wait for the camera to finish saving.' :
    !known ? 'Check the camera. Waiting for a confirmed recording status.' :
    waiting ? 'Waiting for the camera to confirm.' :
    !recording && policy().changed ? 'Save or undo the camera selection on Device first.' :
    !recording && c.storage_error ? 'Check module storage before starting a clip.' :
    c.rec_test !== 1 || (!recording && (c.camera_busy || c.telemetry?.storage_block)) ?
      $('camera-warnings').textContent || 'Check the camera mode and storage.' : '';
  return { recording, starting, stopping, known, wifi, state, block };
}
function renderRecordingTest() {
  const button = $('test-recording'), c = current;
  $('test-panel').hidden = !c;
  if (!c) { button.disabled = true; return; }
  const { recording, starting, stopping, known, wifi, state, block } = recordingTestState(c);
  $('test-update').hidden = !!wifi || c.rec_test !== undefined;
  setText('test-status', cameraNames[c.camera] + ' · ' + state);
  $('test-status').classList.toggle('active', !!(known && recording && !wifi && !c.saving));
  setText('test-hint', block || ([3, 4, 6].includes(c.record_result) ? $('device-status').textContent :
    recording ? 'Stop recording before you disconnect. Wait for the clip to finish saving.' :
    'Record a test clip on the camera. The radio trigger is paused during setup.'));
  setText('test-recording', starting ? 'Starting…' : stopping ? 'Stopping…' : recording ? 'Stop recording' : 'Start recording');
  button.classList.toggle('stop', recording);
  button.disabled = !!busy || !client || !!block;
}

function renderControls() {
  const unavailable = busy || !client;
  const readOnly = !current || busy || !!current?.storage_error || !!current?.reset_pending;
  $('connect').disabled = !supported || busy || !!client;
  $('disconnect').disabled = busy || !transport;
  $('expert').disabled = wifiPage || busy || !!transport;
  $('expert-switch').hidden = wifiPage || !!current || $('connection').hidden;
  $('ttl-install').hidden = !viaTTL() || !$('install-link') || busy || !!transport;
  $('standard-ota').disabled = $('direct').disabled = viaTTL() || $('expert').disabled;
  $('uart').disabled = $('direct').disabled || $('direct').checked;
  $('refresh').disabled = unavailable;
  document.body.classList.toggle('online', !!current);
  $('live').hidden = !current;
  $('camera-section').hidden = $('connection').hidden || !current;
  $('connect').setAttribute('aria-busy', String(busy === true && !current));
  $('camera-controls').disabled = readOnly;
  const selected = Number($('camera').value);
  const options = policy();
  const extended = current?.control_raw !== undefined;
  $('nano-option').disabled = current?.nano_capable !== 1;
  $('nano-update').hidden = !current || !$('nano-option').disabled;
  $('nano-hint').hidden = !current || selected !== NANO;
  const locked = !!busy || !!current?.camera_busy;
  const diag = current?.diagnostics;
  const hasDirection = supportsDirection(diag);
  $('uart-options').hidden = !hasDirection;
  $('uart-direction').disabled = readOnly || !hasDirection || !!current?.camera_busy;
  $('save-uart').disabled = readOnly || locked || !hasDirection ||
    Number($('uart-direction').value) === diag?.saved_uart_direction;
  const wake = current?.camera === 1 && selected === 1 && [0, 1].includes(current.dji_wake);
  $('dji-wake').hidden = !wake;
  if (wake) {
    const peer = current.wake_peer;
    const known = hasWakePeer(current);
    setText('dji-wake-state', known ?
      'Auto wake ' + (current.dji_wake ? 'on' : 'off') + ' · ' + peer.slice(0, 12).match(/../g).join(':') + '/' + peer.at(-1) +
      (current.link_paused ? ' · Link paused' : '') : 'Pair and save a camera to enable auto wake.');
    setText('set-dji-wake', current.dji_wake ? 'Disable auto wake' : 'Enable auto wake');
    $('set-dji-wake').disabled = readOnly || locked || !known || (!current.dji_wake && !!current.link_paused);
  }
  setText('camera-info', cameraNotes[selected] || '');
  $('wiring-link').hidden = !current;
  if (current) wiringPreview();
  $('save-camera').disabled = locked || !options.changed || !selected || (selected === NANO && $('nano-option').disabled);
  $('save-camera').hidden = !options.changed;
  $('settings-controls').disabled = readOnly || options.changed || current?.settings_raw === undefined;
  const editing = !$('recording').hidden || !$('layout').hidden;
  const gate = !current ? 'Connect to edit settings and manage your device.' :
    options.changed && editing ? 'Save your camera choice or reselect the current camera to continue.' : '';
  $('gate').hidden = !$('connection').hidden || !gate;
  if ($('gate').firstElementChild.textContent !== gate) $('gate').firstElementChild.textContent = gate;
  setText('settings-hint', current && current.settings_raw === undefined ?
    'Update the firmware to edit recording settings.' : '');
  $('layout-hint').hidden = !current || current.osd_layout_version === 1;
  // Older firmware exposes the count only as a recording setting.
  const legacy = current && current.osd_layout_version !== 1;
  const owner = legacy ? $('trigger-controls') : $('layout-heading');
  if ($('line-selector').parentElement !== owner) owner.append($('line-selector'));
  $('line-selector').hidden = !legacy;
  $('line-selector').firstElementChild.classList.toggle('sr-only', !legacy);
  for (const button of $('line-buttons').children) button.disabled = current?.settings_raw === undefined;
  $('osd').disabled = current?.settings_raw === undefined;
  $('osd-link').href = legacy ? '#recording' : '#layout';
  $('record-controls').disabled = readOnly || !extended;
  $('record-mode').disabled = !extended;
  setText('mode-hint', modes[Number($('record-mode').value)]);
  $('automatic').hidden = !options.automatic;
  $('retry-hint').hidden = !$('auto-record').checked;
  setText('user-label', [2, 3].includes(Number($('record-mode').value)) ? 'Recording button' : 'Recording switch');
  showField('stop-delay', options.delay);
  showField('low-remaining', extended);
  showField('heads-up', extended);
  showField('ble-tx', current?.tx !== undefined);
  showField('gopro-auto-wake', options.gopro);
  showField('hilight-user', options.tag);
  const conflict = switchConflict(options), previous = $('switch-conflict').textContent;
  // Dismiss only the same validation error after a correction or undo.
  if (previous && previous !== conflict && $('result').textContent === previous) $('result').hidden = true;
  setText('switch-conflict', conflict);
  showField('user', options.user || !!conflict);
  $('action2-option').hidden = !options.action2;
  $('action2-auto-video').disabled = !options.action2 || current.action2_controls !== 1;
  $('action2-update').hidden = !options.action2 || current.action2_controls === 1;
  $('action2-tokens').hidden = current?.action2_controls !== 1;
  renderRecordingTest();
  renderDraft();
  $('layout-controls').disabled = readOnly || options.changed || current?.osd_layout_version !== 1;
  renderLayout();
  $('export-diagnostics').disabled = busy || !current;
  $('wifi-controls').disabled = unavailable || !current?.wifi_capable;
  $('wifi-enter').disabled = locked || !current || !$('wifi-credentials').textContent || !!current.wifi_active;
  $('wifi-exit').hidden = !current?.wifi_active;
  $('wifi-exit').disabled = unavailable;
  $('reset-controls').disabled = unavailable || current?.reset_capable !== 1;
  $('reset-device').disabled = locked || !current || !$('reset-confirm').checked;
  const block = pairingBlock(current, selected);
  const picker = current?.telemetry?.picker_version === 1;
  setText('pair-label', picker ? 'Find cameras' : 'Pair camera');
  $('pair').disabled = unavailable || !!block;
  let pairHint = block || (picker ?
    'Put the new camera in pairing mode, then choose it from the nearby list. Searching keeps your saved pairing.' :
    (current.profile_save_error ? profileWarning : current.phase === 7 ?
    'Camera connected. Skip pairing unless you want to replace it.' :
    'Let a saved camera reconnect. For a new pairing, put only the intended camera in pairing mode and watch its screen.') +
    (selected === 3 ? ' A new search clears the saved GoPro pairing.' : ''));
  $('pair-hint').hidden = !block && $('camera-panel').hidden && !current?.profile_save_error && (picker || selected !== 3);
  if (!block && picker && selected === 2 && Number.isInteger(current.diagnostics?.a2?.saved)) {
    const count = current.diagnostics.a2.saved;
    pairHint = count + ' / 5 cameras saved. Choose the camera and confirm on its screen if prompted. ' +
      (count === 5 ? 'Adding a new camera replaces the least recently used one.' : 'The last camera is tried first.');
  }
  setText('pair-hint', pairHint);
  $('package').disabled = busy;
  const problem = current && pkg ? updateProblem(pkg, current) : '';
  setText('package-error', problem);
  $('flash').disabled = locked || !current || !pkg || !!current.reset_pending || !!problem;
  $('cancel').disabled = !flashing || cancelRequested;
  $('update-link').hidden = !$('tools').hidden || !updating;
  setText('connection-badge', busy ? 'Busy' : client ? (current.wifi_active ? 'Wi-Fi' : viaTTL() ? 'USB–TTL' : 'USB') + ' connected' : 'Offline');
  $('connection-badge').classList.toggle('connected', !!client);
  firmwarePanel?.(current, locked || !!current?.reset_pending, updating);
}
// Use the same field names and input types for loading and saving a draft.
const basicFields = {tx: 'ble-tx', user_mode_id: 'user', led_percent: 'led', low_battery_percent: 'low-battery',
  link_paused: 'link-pause', action2_auto_video: 'action2-auto-video', gopro_auto_wake: 'gopro-auto-wake', hilight_user: 'hilight-user'};
const controlFields = {record_mode: 'record-mode', stop_delay_seconds: 'stop-delay', auto_record: 'auto-record',
  auto_stop: 'auto-stop', low_remaining_seconds: 'low-remaining', heads_up_warnings: 'heads-up'};
function populateFields(fields, data) {
  for (const [key, id] of Object.entries(fields)) {
    const input = $(id);
    input[input.type === 'checkbox' ? 'checked' : 'value'] = data[key];
  }
}
function showInfo(value, populate) {
  if (current?.tx === undefined && value.tx !== undefined) $('ble-tx').value = value.saved_tx ?? value.tx;
  current = value;
  setText('version', value.version);
  const nano = value.camera === NANO, action2 = value.camera === ACTION2;
  const telemetry = value.telemetry;
  const d = value.diagnostics;
  if (populate === 'all' || populate === 'uart' || $('uart-options').hidden)
    $('uart-direction').value = String(d?.saved_uart_direction ?? 0);
  setText('uart-state', d ? (value.wifi_active ? 'UART inactive in Wi-Fi setup' :
    'Active setting · ' + directions[d.uart_direction]) + ' · Next startup · ' + directions[d.saved_uart_direction] : '');
  $('wake-result').hidden = !d?.wake_result;
  setText('wake-result', d?.wake_result ?
    'This startup · ' + d.wake_result + ' · Broadcasts sent · ' + d.wake_broadcasts : '');
  $('flight-observation').hidden = !d?.wait;
  setText('flight-observation', !d?.wait ? '' : Number.isInteger(d.sample_age_s) ?
    'Before setup · ' + d.sample_age_s + ' s ago · ' + d.wait + '. See Tools for control history.' : d.wait);
  $('control-history').hidden = false;
  updateRows('control-snapshot', controlHistory(value));
  overview(value);
  let status = value.command_pending ? 'Waiting for the camera command to finish' : value.saving ? 'Camera busy or saving' : !value.recording_valid ? 'Recording status unconfirmed' : value.recording ? 'Recording' : 'Camera idle';
  const recordResults = ['', 'Starting recording. Waiting for camera confirmation.', 'Waiting for the camera to confirm that recording has stopped.', 'Recording failed to start. Check the camera.', 'Recording has not stopped. Keep the camera powered on.', 'Recording status unknown. Check the camera.', 'Recording stopped unexpectedly. Check the camera.'];
  if (recordResults[value.record_result]) status = recordResults[value.record_result];
  else if (value.stop_delay_remaining) status = `QuadREC will request a stop in ${value.stop_delay_remaining} s. Wait for camera confirmation.`;
  else if (telemetry?.starting) status = recordResults[1];
  setText('device-status', status);
  const pairing = [3, 5].includes(value.phase) && value.camera !== 3;
  $('pair-code').hidden = !pairing;
  setText('pair-code', pairing ? `Pairing code ${String(value.pairing_code ?? 0).padStart(4, '0')} · Confirm on the camera screen.` : '');
  const messages = [];
  const liveClip = value.recording && value.recording_valid && value.phase === 7 && !value.saving && value.rec_test === 1;
  if (value.camera_busy) messages.push(liveClip ? 'The camera is recording. Disconnecting will leave it running.' :
    'Wait for camera standby before saving, resetting or updating. You can still edit drafts.');
  if (value.profile_save_error) messages.push(profileWarning);
  if (value.pending_verify) messages.push('The new firmware is completing its first boot checks.');
  if (value.storage_error) messages.push('A storage error prevents saving the camera selection and settings. Repair storage or update the firmware.');
  if (value.reset_pending) messages.push('Reset incomplete. Restart the module. If the problem persists, check storage and consider a factory reset.');
  if (value.stop_storage_error) messages.push('Could not save the pending stop request. It may be lost on restart. Check recording on the camera.');
  if (value.saved_settings_raw !== undefined && value.saved_settings_raw !== value.settings_raw) messages.push('Restart to apply the saved settings.');
  if (value.settings_raw === undefined) messages.push('Update the firmware to access basic settings.');
  if (value.control_raw === undefined) messages.push('Update the firmware to configure ARM, button modes and the stop delay.');
  else if (value.saved_control_raw !== value.control_raw) messages.push('Restart to apply the saved recording settings.');
  const pending = $('pending'), message = messages.join(' ');
  const linkLabel = 'Go to recording controls';
  if (pending.textContent !== message + (liveClip ? ' ' + linkLabel : '')) {
    pending.textContent = message;
    if (liveClip) {
      const link = document.createElement('a');
      link.href = '#recording';
      link.textContent = linkLabel;
      pending.append(' ', link);
    }
  }
  $('pending').classList.toggle('camera-only', !!value.camera_busy && messages.length === 1 && value.rec_test !== undefined);
  setText('preflight-status', value.wifi_active ?
    'Exit Wi-Fi when finished. Check recording and the OSD on the hardware.' :
    telemetry?.storage_block ? 'New recordings are blocked. Check camera storage before the next clip.' :
    viaTTL() ? 'Disconnect the adapter before reconnecting the FC. Verify recording and the OSD before flight.' :
    'After the FC power cycle, verify that the OSD updates and the camera starts and stops recording.');
  const duration = seconds => seconds == null ? 'unknown' : `${Math.floor(seconds / 60)}:${String(seconds % 60).padStart(2, '0')}`;
  const storage = nano ? 'Internal free space' : action2 ? 'Free space' : 'SD free space';
  let cameraTelemetry = telemetry ?
    `Recording ${telemetry.record_time_estimated ? 'about ' : ''}${duration(telemetry.record_time)} · Time left ${duration(telemetry.remain_time)} · ${storage} ${telemetry.remain_capacity == null ? 'unknown' : telemetry.remain_capacity + ' MB'} · ${telemetry.parameters || 'Unknown format'}` :
    'This firmware provides no detailed telemetry. Unsupported or stale readings appear as unknown.';
  if (telemetry) {
    const details = [telemetry.mode, telemetry.eis,
      telemetry.total_capacity != null && `Total capacity ${telemetry.total_capacity} MB`,
      telemetry.battery_mv != null && `Battery voltage ${telemetry.battery_mv} mV`,
      telemetry.battery_temp_c10 != null && `Battery temperature ${(telemetry.battery_temp_c10 / 10).toFixed(1)} °C`,
      telemetry.battery_ma != null && `Battery current (experimental) ${telemetry.battery_ma} mA`,
      telemetry.preset != null && 'Preset ' + telemetry.preset,
      telemetry.hilights != null && 'HiLight ' + telemetry.hilights].filter(Boolean);
    if (details.length) cameraTelemetry += ' · ' + details.join(' · ');
  }
  setText('camera-telemetry', cameraTelemetry);
  const warnings = [[1, 'No SD card'], [2, 'SD card full'], [4, 'SD card format error'], [8, 'SD card writes too slow'],
    [8192, 'Check camera storage (zero free space)'], [16384, 'SD card busy'], [32768, 'SD card changed'],
    [16, 'Switch to video mode'], [32, 'Camera too hot'], [64, 'Camera too cold'], [128, 'Low recording time remaining'],
    [256, 'Low camera battery'], [512, 'Wake the camera'], [1024, 'Pre-recording only. Recording has not started'],
    [2048, 'Internal storage full'], [4096, 'Storage full']];
  setText('camera-warnings', warnings.filter(([bit]) => telemetry?.warnings & bit).map(([, text]) => text).join(' · '));
  // A restart after saving one section must not discard drafts in the others.
  const all = populate === 'all', layout = all || populate === 'layout', settings = all || populate === 'settings';
  const saved = (settings || layout) && value.settings_raw !== undefined ? savedSettings(value) : null;
  if (layout || (settings && value.osd_layout_version !== 1)) $('osd').value = saved?.osd_lines ?? '2';
  if (layout) (value.saved_osd_layout ?? ['', '', '', '']).forEach((row, i) => { layoutInputs[i].value = row; });
  if (all || populate === 'camera') $('camera').value = value.camera;
  if (settings) {
    if (saved) populateFields(basicFields, saved);
    if (value.control_raw === undefined) $('record-mode').value = '0';
    else populateFields(controlFields, savedControl(value));
  }
  renderControls();
}
async function closeConnection(sendExit = true) {
  if (client && sendExit && !client.uncertain && !transport?.error && (!viaTTL() || client.sequence > 0)) { try { await client.request(CMD.EXIT, undefined, 300, 1); } catch {} }
  client = null; current = null;
  setCameraPanel(false);
  $('wiring').open = $('telemetry').open = false;
  $('control-history').hidden = true;
  $('flight-observation').hidden = true;
  $('flight-observation').textContent = '';
  $('control-snapshot').replaceChildren();
  $('reset-confirm').checked = $('direct').checked = false;
  updateTransportLabel();
  for (const id of ['board', 'version', 'phase', 'battery']) $(id).textContent = '—';
  for (const id of ['preflight-status', 'camera-telemetry', 'camera-warnings', 'pending', 'pair-code', 'wifi-credentials']) $(id).textContent = '';
  $('pair-code').hidden = true;
  $('device-status').textContent = viaTTL() ? 'USB–TTL disconnected.' : wifiPage ? 'Disconnected. The module may still be in Wi-Fi mode. Reconnect and select Exit Wi-Fi or power cycle the module.' : 'Disconnected. Power cycle the flight controller to restore normal control.';
  if (transport) { const closing = transport; transport = null; await closing.close(); }
}
function usbLost() {
  result('USB disconnected. The last operation may be unconfirmed. Reconnect and refresh the device status.', 'error');
  return closeConnection(false);
}
async function run(action, disconnectOnError = true) {
  if (busy) return;
  busy = true;
  clearTimeout(poll);
  renderControls();
  try {
    // Reserve the next turn immediately. Never interleave a command with a
    // multi-packet status read, or run it after a failed read disconnected us.
    if (reading) {
      await reading;
      if (!client) return;
    }
    await action();
  } catch (error) {
    result(error.message || String(error), 'error');
    // A local ZIP error leaves the device session intact. For transport
    // failures closeConnection skips EXIT when the outcome is uncertain.
    if (disconnectOnError) await closeConnection();
  } finally {
    if (transport?.error) await usbLost();
    busy = false; flashing = updating = false; renderControls();
    schedulePoll();
  }
}
function runWhenIdle(action) {
  return run(() => {
    if (current.camera_busy)
      return result('Device status changed. Wait for standby and try again.', 'error');
    return action();
  });
}
function schedulePoll() {
  if (!client || busy) return;
  const confirming = [1, 2].includes(current.record_result) || current.saving || current.telemetry?.starting;
  const interval = current.diagnostics?.a2?.v === 1 ? 2000 : 8000;
  poll = setTimeout(pollStatus, current.rec_test !== undefined && confirming ? 750 : interval);
}
function pollStatus() {
  if (!client || busy || reading) return;
  if (wifiPage && current?.wifi_active && Date.now() - lastActivity >= 600000) {
    return run(async () => {
      await client.request(CMD.RUN);
      await closeConnection(false);
      result('Wi-Fi exit requested after 10 minutes without input. Power-cycle the FC if you used USB passthrough.');
    });
  }
  reading = client.info().then(value => {
    if (JSON.stringify(value) !== JSON.stringify(current)) showInfo(value);
  }).catch(async error => {
    result(error.message || String(error), 'error');
    await closeConnection();
    renderControls();
  }).finally(() => {
    reading = null;
    schedulePoll();
  });
  return reading;
}
if (wifiPage) {
  for (const event of ['pointerdown', 'keydown', 'input', 'scroll'])
    document.addEventListener(event, () => { lastActivity = Date.now(); }, { passive: true });
}
$('connect').addEventListener('click', () => {
  if (!wifiPage && !viaTTL() && !$('direct').checked && !$('uart').reportValidity()) return;
  return run(connect);
});
async function connect() {
  $('result').hidden = true;
  $('wifi-credentials').textContent = '';
  if (wifiPage) { transport = new HttpTransport(); await transport.open(); }
  else {
    let port;
    try { port = await navigator.serial.requestPort(); }
    catch (error) {
      if (error.name === 'NotFoundError') return result(viaTTL() ? 'No port selected. Choose your USB–TTL adapter.' : 'No port selected. Choose the flight controller USB port when ready.');
      throw error;
    }
    transport = new SerialTransport(port);
    transport.onDisconnect = () => { if (!busy) run(usbLost); };
    // A direct adapter can change speed without Betaflight line coding.
    transport.dynamicBaud = viaTTL();
    transport.standardOnly = !viaTTL() && $('standard-ota').checked;
    await transport.open();
    if (!viaTTL() && !$('direct').checked) await enterPassthrough(transport, $('uart').value, log);
  }
  client = new Client(transport);
  const info = viaTTL() ? await connectTTL() : await client.info(true);
  if (!info) return;
  showInfo(info, 'all');
  result(viaTTL() ? 'Connected directly to QuadREC. Open Tools to update firmware.' :
    wifiPage ? 'Connected to the local Wi-Fi page. Camera and flight controller controls are disabled. Exit Wi-Fi when finished.' : 'Connected to QuadREC. Radio recording controls and the OSD are paused. Power cycle the flight controller when finished.', 'success');
}
async function connectTTL() {
  const button = $('connect'), cancel = $('cancel-connect'), hint = $('connection-hint');
  const label = button.textContent, originalHint = hint.textContent;
  let cancelled = false, explainedWait = false;
  cancel.hidden = cancel.disabled = false;
  cancel.onclick = () => {
    cancelled = cancel.disabled = true;
    button.textContent = 'Canceling';
  };
  hint.textContent = 'Waiting for QuadREC. Keep the board powered on with BOOT released.';
  try {
    const summary = await client.helloTTL({
      cancelled: () => cancelled,
      progress(elapsed, limit) {
        button.textContent = `Connecting · ${Math.floor(elapsed / 1000)} / ${limit / 1000} s`;
        if (elapsed >= 2500 && !explainedWait) {
          explainedWait = true;
          hint.textContent = 'Retrying automatically. If you recently closed or refreshed the page, the previous connection can take up to 30 seconds to expire.';
        }
      },
    });
    cancel.hidden = true;
    if (cancelled) {
      await closeConnection();
      result('USB–TTL connection canceled.');
      return null;
    }
    button.textContent = 'Reading settings';
    hint.textContent = 'QuadREC responded. Loading device details.';
    return await client.readDetails(summary);
  } catch (error) {
    if (error instanceof TimeoutError && client?.sequence > 0 && client.uncertain)
      throw new Error('QuadREC responded, but reading device details timed out. Keep the board powered on and reconnect.');
    throw error;
  } finally {
    cancel.hidden = true;
    cancel.onclick = null;
    button.textContent = label;
    hint.textContent = originalHint;
  }
}
const uartHint = $('connection-hint').textContent;
const fcLabels = ['connection-title', 'connection-description', 'connect', 'maintenance-notice', 'pin-host', 'speed-hint']
  .map(id => [id, [...$(id).childNodes]]);
function setExpertMode() {
  const ttl = viaTTL();
  document.body.classList.toggle('ttl', ttl);
  $('ttl-wiring').hidden = !ttl;
  $('direct').checked = false;
  $('result').hidden = true;
  if (ttl) {
    $('connection-title').textContent = 'Connect via USB–TTL';
    $('connection-description').textContent = 'For settings and updates, start QuadREC normally with BOOT released. Select the adapter’s serial port.';
    $('connect').textContent = 'Connect to board';
    $('pin-host').textContent = 'USB–TTL adapter';
    $('speed-hint').textContent = 'USB–TTL updates use compression and up to 921600 baud when supported. Setup and restart verification use 115200 baud.';
    $('maintenance-notice').textContent = 'Disconnect the FC and flight battery before wiring. Use 3.3 V logic and a separate regulated board supply. Leave adapter VCC, DTR and RTS disconnected.';
  } else {
    for (const [id, nodes] of fcLabels) $(id).replaceChildren(...nodes);
  }
  updateTransportLabel();
}
function updateTransportLabel() {
  if (wifiPage) return;
  const direct = $('direct').checked, uart = $('uart').value;
  $('transport-label').textContent = viaTTL() ? 'USB–TTL · 115200' : direct ? 'USB · Passthrough' : 'USB · MSP 115200';
  $('uart').closest('label').hidden = viaTTL() || direct;
  $('connection-hint').textContent = viaTTL() ? ($('install-link') ? 'Use Flash blank board only for first installation or recovery.' : 'For first installation or recovery, use Expert mode on the hosted site.') :
    direct ? 'Reconnecting to the UART already in passthrough. No UART selection needed.' :
    uart ? 'Check that MSP is enabled at 115200 on UART' + uart + ' in Betaflight.' : uartHint;
  renderControls();
}
$('expert').addEventListener('change', () => {
  setExpertMode();
  $('connection-title').scrollIntoView({ block: 'center' });
});
$('direct').addEventListener('change', updateTransportLabel);
$('uart').addEventListener('change', updateTransportLabel);
$('disconnect').addEventListener('click', () => {
  const drafts = [];
  if (policy().changed) drafts.push('Camera');
  if (supportsDirection(current?.diagnostics) &&
      Number($('uart-direction').value) !== current.diagnostics.saved_uart_direction) drafts.push('UART');
  if (recordingChanged()) drafts.push('Recording');
  if (layoutChanges().changed) drafts.push('OSD');
  if (drafts.length && !confirm('Disconnect and discard unsaved changes in ' + drafts.join(', ') + '?')) return;
  return run(async () => {
    await closeConnection();
    result(viaTTL() ? 'USB–TTL disconnected. Power off before changing the wiring.' :
      wifiPage ? 'Disconnected from this page. The module is still in Wi-Fi mode. Hold BOOT for 1.2 seconds and release to exit.' : 'Disconnected. Power cycle the flight controller to exit passthrough.');
  });
});
$('refresh').addEventListener('click', () => {
  // run() waits for any in-flight poll, which already refreshes the same fields.
  const polling = !!reading;
  return run(async () => {
    if (!polling) showInfo(await client.info());
    result('Status refreshed. Your draft settings are unchanged.', 'success');
  });
});
for (const id of ['camera', 'uart-direction', 'record-mode', 'auto-record', 'auto-stop', 'osd', 'hilight-user', 'user']) {
  $(id).addEventListener('change', () => { hideSuccess(); renderControls(); });
}
$('test-recording').addEventListener('click', () => {
  const start = !current.recording;
  $('result').hidden = true;
  return run(async () => {
    const { recording, block } = recordingTestState(current);
    if (block || recording === start)
      return result(block || 'Recording status changed. Check the camera before trying again.', 'error');
    try {
      await client.request(CMD.TEST_RECORDING, Uint8Array.of(Number(start)));
      log(start ? 'Recording start requested.' : 'Recording stop requested.');
    } catch (error) {
      if (!(error instanceof DeviceError)) throw error;
      result('The module declined the recording request. Check the updated camera status.', 'error');
    }
    showInfo(await client.info());
  });
});
$('save-camera').addEventListener('click', () => runWhenIdle(async () => {
  const camera = Number($('camera').value); await client.request(CMD.CAMERA, Uint8Array.of(camera));
  showInfo(await client.reboot({ camera }), 'camera'); result('Camera selection saved and verified after restart.', 'success');
}));
$('save-uart').addEventListener('click', () => {
  const direction = Number($('uart-direction').value);
  if (direction && !confirm('Use ' + directions[direction] + ' UART direction at next startup? Check the wiring first. An incorrect choice can stop USB passthrough. Use module Wi-Fi to restore Auto.')) return;
  runWhenIdle(async () => {
    showInfo(await client.setUartDirection(current, direction), 'uart');
    result('UART direction saved and verified. Power-cycle the module to apply it, then check the Betaflight connection.', 'success');
  });
});
$('set-dji-wake').addEventListener('click', () => runWhenIdle(async () => {
  const enabled = !current.dji_wake;
  showInfo(await client.setDjiWake(current, enabled));
  result('Auto wake ' + (enabled ? 'enabled' : 'disabled') + ' for this camera from the next normal startup.', 'success');
}));
function recordingDraft() {
  const options = policy();
  const fields = current.control_raw === undefined ? basicFields : {...basicFields, ...controlFields};
  const changes = {};
  for (const [key, id] of Object.entries(fields)) {
    const input = $(id);
    if (key === 'tx' && current.tx === undefined) continue;
    if (key === 'action2_auto_video' && input.disabled || key === 'gopro_auto_wake' && !options.gopro ||
        key === 'hilight_user' && !options.tag) continue;
    const value = input.type === 'checkbox' ? input.checked : input.type === 'number' ? input.valueAsNumber : Number(input.value);
    if (key === 'stop_delay_seconds' && !options.delay && (!Number.isInteger(value) || value < 0 || value > 30)) continue;
    changes[key] = value;
  }
  if (current.osd_layout_version !== 1) changes.osd_lines = Number($('osd').value);
  return changes;
}
function recordingChanged() {
  if (current?.settings_raw === undefined) return false;
  const saved = {...savedSettings(current), ...(current.control_raw === undefined ? {} : savedControl(current))};
  return Object.entries(recordingDraft()).some(([key, value]) => saved[key] !== value);
}
function renderDraft() {
  const changed = recordingChanged();
  const restart = current?.settings_raw !== undefined && (current.settings_raw !== (current.saved_settings_raw ?? current.settings_raw) ||
    current.tx !== (current.saved_tx ?? current.tx) ||
    current.control_raw !== (current.saved_control_raw ?? current.control_raw));
  setText('draft-status', changed ? 'Unsaved changes' : restart ? 'Restart to apply saved settings' : '');
  $('undo-settings').hidden = !changed;
  $('save-settings').disabled = !!busy || !!current?.camera_busy || (!changed && !restart);
}
$('settings-controls').addEventListener('input', () => { hideSuccess(); renderDraft(); });
$('undo-settings').addEventListener('click', () => showInfo(current, 'settings'));
$('save-settings').addEventListener('click', () => {
  // Disabled fieldsets skip native validation, so check before run() locks them.
  for (const field of $('settings-controls').elements) {
    if (!field.checkValidity()) {
      const group = field.closest('details');
      if (group) group.open = true;
      field.reportValidity();
      return;
    }
  }
  const conflict = switchConflict(policy());
  if (conflict) return result(conflict, 'error');
  const changes = recordingDraft();
  return runWhenIdle(async () => {
    showInfo(await client.setSettings(changes), 'settings');
    result('Settings saved and verified after restart.', 'success');
  });
});
async function pickCamera() {
  const dialog = $('picker'), options = $('nearby'), choose = $('choose-camera');
  options.replaceChildren();
  choose.disabled = true;
  let index = -1, started = false, confirmed = false, list;
  $('scan-status').textContent = 'Searching for ' + $('camera').selectedOptions[0].text + '…';
  $('cancel-scan').onclick = () => dialog.close();
  choose.onclick = () => { confirmed = index >= 0; dialog.close(); };
  dialog.showModal();
  try {
    await client.request(CMD.SCAN);
    started = true;
    const deadline = performance.now() + 85000;
    while (dialog.open && performance.now() < deadline) {
      const scan = await client.nearby();
      if (!dialog.open) break;
      if (scan.state === 'ready' && !list) {
        list = scan;
        if (!scan.cameras.length) return result('No matching cameras found. Wake the camera, enable pairing and try again.');
        $('scan-status').textContent = 'Select one camera. Strongest signals appear first.';
        scan.cameras.forEach((c, i) => {
          const label = document.createElement('label'), button = document.createElement('input');
          button.type = 'radio'; button.name = 'peer'; button.value = String(i);
          button.onchange = () => { index = i; choose.disabled = false; };
          const name = document.createElement('strong'), details = document.createElement('small');
          name.textContent = c.name || 'Unnamed camera';
          details.textContent = c.address + (c.type ? ' · Random' : ' · Public') + ' · ' + c.rssi + ' dBm';
          name.append(details); label.append(button, name); options.append(label);
        });
      } else if ((list && scan.id !== list.id) || !['waiting', 'scanning', 'ready'].includes(scan.state)) {
        return result('The scan ended. Check the camera and search again.', 'error');
      }
      await sleep(500);
    }
  } finally {
    dialog.close();
    if (started && !confirmed && client && !client.uncertain) await client.request(CMD.CANCEL_SCAN);
  }
  if (!confirmed) return result('Search cancelled or expired. No camera was selected.');
  await client.chooseCamera(list, index);
  result('Pairing with ' + list.cameras[index].address + '. Check the camera for an approval prompt.');
  const deadline = performance.now() + 140000;
  while (performance.now() < deadline) {
    await sleep(1000);
    const status = await client.nearby();
    const value = await client.info(); showInfo(value);
    if (status.id !== list.id) break;
    if (status.state === 'save_error') return result(profileWarning, 'error');
    if (status.state === 'failed') return result(pairingFailure(value), 'error');
    if (status.state === 'saved') return result('Verified and saved ' + list.cameras[index].address + '. Check reconnection after restart.', 'success');
    if (!['queued', 'pairing'].includes(status.state)) break;
  }
  result('Pairing outcome unconfirmed. Check camera status before trying again.', 'error');
}
$('pair').addEventListener('click', async () => {
  const hadPicker = current?.telemetry?.picker_version === 1;
  await run(pairCamera);
  if (hadPicker && document.activeElement === document.body) $('pair').focus({preventScroll: true});
});
async function pairCamera() {
  const block = pairingBlock(current, Number($('camera').value));
  if (block) return result(block, 'error');
  if (current.telemetry?.picker_version === 1) return pickCamera();
  if (current.camera === 3 && !window.confirm('Start a new GoPro search? This clears the saved GoPro pairing and Bluetooth bond.')) return;
  await client.request(CMD.PAIR); result('Pairing for up to 120 seconds. Watch for a prompt on the camera.');
  const deadline = performance.now() + 120000;
  while (performance.now() < deadline) {
    await sleep(1000); const value = await client.info(); showInfo(value);
    if (value.profile_save_error && !value.command_pending && [7, 11].includes(value.phase))
      return result(profileWarning, 'error');
    if (value.phase === 7 && !value.command_pending) { result('Camera paired and connected. Check reconnection after restart.', 'success'); return; }
    if ([9, 10, 11, 12].includes(value.phase) && !value.command_pending) {
      return result(phases[value.phase] + '. Check the camera model and pairing mode, then try again.', 'error');
    }
  }
  result('Pairing unconfirmed. Check the camera screen and refresh the device status.', 'error');
}
$('save-layout').addEventListener('click', () => {
  renderLayout();
  if ($('save-layout').disabled) return;
  for (const input of layoutInputs) if (!input.reportValidity()) return;
  return runWhenIdle(async () => {
    const count = current.settings_raw === undefined ? undefined : Number($('osd').value);
    showInfo(await client.setLayout(layoutInputs.map(input => input.value), count), 'layout');
    result('OSD layout saved and verified after restart.' + (count ? ' Active lines · ' + count : ''), 'success');
  });
});
$('reset-layout').addEventListener('click', () => {
  for (const field of layoutInputs) field.value = '';
  editLayout();
});
$('reset-confirm').addEventListener('change', renderControls);
$('reset-scope').addEventListener('change', () => { $('reset-confirm').checked = false; renderControls(); });
$('reset-device').addEventListener('click', () => runWhenIdle(async () => {
  if (!$('reset-confirm').checked) throw new Error('Confirm the reset scope first.');
  const scope = Number($('reset-scope').value);
  $('reset-confirm').checked = false;
  const value = await client.resetDevice(scope);
  if (value) {
    if (scope === 2) $('wifi-credentials').textContent = '';
    showInfo(value, 'all');
    result(scope === 1 ? 'Pairings cleared and restart verified. Settings retained. Turn off Link Pause and pair again when you need the camera.' : 'Factory reset and restart verified. Set up the camera and recording controls again.', 'success');
  } else {
    await closeConnection(false);
    result('Factory reset request saved and restart requested. Wi-Fi cannot verify completion. Reconnect via USB and refresh the status.');
  }
}));
$('wifi-info').addEventListener('click', () => run(async () => {
  const {ssid, password, url} = JSON.parse(new TextDecoder().decode(await client.request(CMD.WIFI_INFO)));
  $('wifi-credentials').textContent = `Hotspot  ${ssid}\nPassword ${password}\nURL      ${url}\nSave these details before entering Wi-Fi mode.`;
}));
$('wifi-enter').addEventListener('click', () => runWhenIdle(async () => {
  const credentials = $('wifi-credentials').textContent;
  if (!credentials) throw new Error('Read and save the Wi-Fi details first.');
  try { await client.request(CMD.WIFI_ENTER, undefined, 1000, 1); }
  finally { await closeConnection(false); }
  $('wifi-credentials').textContent = credentials;
  result('Wi-Fi mode requested. Connect your phone to the hotspot in Tools → Wi-Fi maintenance and open the URL. If the hotspot does not appear, check the module status again.' + (viaTTL() ? '' : ' The flight controller is still in passthrough. Power cycle it when finished.'));
}));
$('wifi-exit').addEventListener('click', () => run(async () => {
  await client.request(CMD.RUN); await closeConnection(false);
  result('The module accepted the request to exit Wi-Fi and will restart. If you used USB passthrough, power cycle the flight controller. Once the hotspot disappears, check that the camera and OSD work again.');
}));
$('package').addEventListener('change', () => run(async () => {
  pkg = null; $('package-info').textContent = 'Checking update package…';
  const file = $('package').files[0]; if (!file) { $('package-info').textContent = 'No update package selected.'; return; }
  try {
    if (file.size > 0x410000) throw new Error('The update package exceeds the size limit.');
    pkg = await loadPackage(new Uint8Array(await file.arrayBuffer()));
  }
  catch (error) { $('package-info').textContent = 'Package verification failed. Select a valid QuadREC update ZIP.'; throw error; }
  const m = pkg.metadata;
  $('package-info').textContent = `${boards[m.board][0]} · v${m.version} · ${(m.size / 1024).toFixed(1)} KiB · SHA-256 verified`;
  const problem = current && updateProblem(pkg, current);
  result(problem || 'Package contents, manifest and hash verified. The module is checked again before writing.', problem ? 'error' : 'success');
}, false));
// Only the hosted site attaches a release panel. Both paths use the same
// session, cancellation, pre-write device checks and post-reboot verification.
export function attachFirmwarePanel(render) {
  if (wifiPage) return;
  firmwarePanel = render;
  renderControls();
  return (download, device) => {
    if (current !== device || !current || busy || current.camera_busy || current.reset_pending ||
        updateProblem(download, current)) return;
    $('firmware-section').open = true;
    if ($('tools').hidden) location.hash = 'firmware-section';
    return runWhenIdle(() => flashFirmware(download, device));
  };
}
$('flash').addEventListener('click', () => runWhenIdle(() => flashFirmware(pkg)));
async function flashFirmware(selectedPackage, expectedDevice) {
  flashing = updating = true; cancelRequested = false; $('progress').value = 0; renderControls();
  const started = performance.now(); result('Starting update. Keep power connected, this tab in the foreground and your computer awake.');
  let mode = '', reported = '';
  const value = await client.update(selectedPackage, progress => {
    if (progress.phase === 'prepare') {
      $('progress-text').textContent = 'Preparing firmware and checking USB speed…';
      return;
    }
    mode = progress.baud ? `${progress.baud} baud · ${progress.compressed ? 'Compressed' : 'Standard'}` : 'Wi-Fi';
    if (mode !== reported) { log('Firmware update · ' + mode); reported = mode; }
    if (progress.phase === 'erase') {
      $('progress-text').textContent = mode + ' · Preparing the update partition…';
      return;
    }
    $('progress').value = progress.sent * 100 / progress.total;
    if (progress.phase === 'verify') {
      flashing = false; renderControls(); $('progress-text').textContent = 'Transfer complete · Verifying firmware, restart and fingerprint…';
    } else {
      const rate = progress.sent / ((performance.now() - started) / 1000);
      $('progress-text').textContent = `${mode} · ${Math.floor(progress.sent * 100 / progress.total)}% · ${(progress.sent / 1024).toFixed(0)} / ${(progress.total / 1024).toFixed(0)} KiB · ${(rate / 1024).toFixed(1)} KiB/s`;
    }
  }, () => cancelRequested, expectedDevice);
  showInfo(value, 'all');
  const seconds = ((performance.now() - started) / 1000).toFixed(1);
  $('progress-text').textContent = `Update complete · Version and ELF fingerprint verified · ${mode} · ${seconds} s`;
  log($('progress-text').textContent);
  result(wifiPage ? 'Firmware and ELF fingerprint verified after restart. Exit Wi-Fi when you finish setup.' :
    'New firmware started. Version and ELF fingerprint verified.' + (viaTTL() ? '' : ' Power cycle the flight controller.'), 'success');
}
$('cancel').addEventListener('click', () => { cancelRequested = true; renderControls(); $('progress-text').textContent = 'Canceling after the current packet…'; });
$('clear-log').addEventListener('click', () => { $('log').textContent = ''; });
$('export-diagnostics').addEventListener('click', () => {
  const file = new Blob([JSON.stringify({ captured_at: new Date().toISOString(), device: current,
    log: $('log').textContent, hardware_verified: false }, null, 2)], {type: 'application/json'});
  const link = document.createElement('a'); link.href = URL.createObjectURL(file); link.download = 'quadrec-diagnostics.json';
  link.click(); setTimeout(() => URL.revokeObjectURL(link.href), 1000);
});
window.addEventListener('beforeunload', event => { if (busy || client) { event.preventDefault(); event.returnValue = ''; } });
if ('serial' in navigator) navigator.serial.addEventListener('disconnect', event => {
  if (transport?.port && (event.target === transport.port || event.port === transport.port)) transport.disconnected();
});
document.addEventListener('visibilitychange', () => { if (document.hidden && busy) log('This tab is in the background. Return to it to avoid communication delays.'); });
$('support').textContent = wifiPage ? 'Local Wi-Fi page · No internet access required. Keep this tab in the foreground during updates.' :
  supported ? 'Web Serial ready · Connect via the flight controller’s USB port. All processing stays local.' : 'Use desktop Chrome or Edge with Web Serial and open this page at http://localhost or over HTTPS.';
$('support').hidden = supported;
if (!supported) $('phone-help').open = true;
if (wifiPage) {
  $('first-use').hidden = true;
  $('wifi-enter').hidden = true;
  $('speed-hint').hidden = true;
  $('connect').textContent = 'Connect over Wi-Fi';
  $('disconnect').textContent = 'Disconnect page';
  $('connection-title').textContent = 'Connect to QuadREC';
  $('connection-description').textContent = 'Change settings and update firmware over the module’s Wi-Fi.';
  $('transport-label').textContent = 'Local Wi-Fi';
  $('uart').closest('label').hidden = true; $('direct').closest('label').hidden = true;
  $('standard-ota').closest('label').hidden = true;
  $('connection-hint').textContent = 'Stay on the hotspot even without internet. Wi-Fi exits after 10 idle minutes. Save changes before leaving.';
  document.body.classList.add('wifi');
  $('maintenance-notice').textContent = 'Remove propellers and keep the FC disarmed. Camera and FC controls are paused. Exit Wi-Fi when done. If you used USB passthrough, power-cycle the FC afterward.';
  for (const link of document.querySelectorAll('a[href^="bf-setup.html"]')) link.hidden = true;
  $('help-link').removeAttribute('target');
  $('help-link').href = '#wifi-section'; $('help-link').textContent = 'Wi-Fi help';
} else if (new URLSearchParams(location.search).get('transport') === 'ttl') {
  $('expert').checked = true;
  setExpertMode();
}
showPage();
