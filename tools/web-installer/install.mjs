import { ESPLoader, Transport, ESPRESSIF_VID, USB_JTAG_SERIAL_PID } from './esptool.js';
import { latestRelease, updateBoards } from './release.mjs';
import { detectBoard, prepareInstall, writeInstall, waitForBoot, tryFastBaud, ROM_BAUD, FAST_BAUD } from './flash.mjs';

const $ = id => document.getElementById(id);
let session, writing = false;
let savedPort;
const supported = isSecureContext && !!navigator.serial;
const ttl = new URLSearchParams(location.search).get('transport') === 'ttl';
const model = $('ttl-model');
const bootHint = 'Hold BOOT on the board, power it on or tap RESET, then release BOOT. Keep the adapter plugged in.';

class TtlLoader extends ESPLoader {
  // esptool's speed recovery normally toggles DTR/RTS and reuses the old
  // chip identity. A three-wire adapter needs a fresh manual boot instead.
  async connect(mode, ...args) {
    if (mode !== 'no_reset') throw new Error('Manual boot required.');
    return super.connect(mode, ...args);
  }
  async sync() {
    return waitForBoot(this.transport, () => super.sync(), this.signal, this.notify);
  }
}

function ready() {
  model.disabled = false;
  $('detect').disabled = !supported || (ttl && !model.value);
  if (ttl) $('ttl-instructions').hidden = !model.value;
}

function rememberAdapter(port, slow = false) {
  savedPort = port ? { port, slow } : null;
  $('reuse').hidden = !savedPort;
  $('reuse').textContent = slow ? 'Retry at 115200 baud' : 'Use same adapter';
  $('detect').classList.toggle('primary', !savedPort);
  $('detect').textContent = savedPort ? 'Choose another adapter' : 'Select USB–TTL adapter';
}

if (ttl) {
  document.querySelector('.masthead a[href="index.html"]').href = './?transport=ttl';
  $('native-setup').hidden = true;
  $('ttl-setup').hidden = false;
  $('install-title').textContent = 'Flash via USB–TTL';
  $('detect').textContent = 'Select USB–TTL adapter';
  $('finish').href = './?transport=ttl';
  $('finish').textContent = 'Connect via USB–TTL →';
  $('detect-help').textContent = 'Keep the adapter connected. Check the download pins, TX/RX crossing, ground and board power. Repeat the BOOT sequence while the page waits. The installer starts at 115200 and tests 921600 baud before writing.';
  for (const board of updateBoards) model.add(new Option(board.name + ' · ' + board.size, board.key));
  model.onchange = () => {
    const board = updateBoards.find(b => b.key === model.value);
    $('progress').hidden = $('finish').hidden = true;
    $('transfer').hidden = true;
    if (board) {
      // ROM UART0 pins are fixed, even when the running app uses another UART.
      const [tx, rx] = board.chip === 'ESP32-C6' ? [16, 17] : [21, 20];
      $('rom-pins').textContent = 'Adapter RX ← GPIO' + tx + ' (TX), adapter TX → GPIO' + rx + ' (RX), GND to GND.';
      if (supported) status('Select the adapter once. The installer will wait for BOOT.');
    }
    ready();
  };
}

function status(text, type = '') {
  $('status').textContent = text;
  $('status').className = type;
}
async function close(active, reset) {
  if (session !== active) return;
  session = null;
  $('detected').hidden = true;
  $('confirm').checked = false;
  $('install').disabled = true;
  $('cancel-wait').hidden = true;
  if (reset && !ttl) await active.loader.after('hard_reset').catch(() => {});
  if (active.port.readable || active.port.writable) await active.transport.disconnect().catch(() => {});
  $('detect-row').hidden = false;
  ready();
}

if (supported) {
  ready();
  status(ttl ? 'Select your board to see the download pins.' : 'Connect the ESP32 with a USB data cable, then select its USB Serial/JTAG port.');
  navigator.serial.addEventListener('disconnect', event => {
    if (savedPort && (event.target === savedPort.port || event.port === savedPort.port)) rememberAdapter(null);
    if (!session || (session.port !== event.target && session.port !== event.port)) return;
    session.lost = true;
    session.controller.abort();
    if (session.files && !writing) {
      close(session, false);
      status('USB disconnected. Reconnect and detect the board again.', 'error');
    }
  });
}

async function identify(active, boardKey, fast) {
  const { port, controller: { signal } } = active;
  const transport = active.transport = new Transport(port);
  const Loader = ttl ? TtlLoader : ESPLoader;
  const loader = active.loader = new Loader({ transport, baudrate: fast ? FAST_BAUD : ROM_BAUD,
    romBaudrate: ROM_BAUD, terminal: { clean() {}, writeLine() {}, write() {} } });
  if (ttl) {
    const prefix = fast ? '' : 'Retrying at 115200 baud. ';
    loader.signal = signal;
    loader.notify = reason => {
      if (signal.aborted) return;
      const message = reason === 'normal' ? 'Normal boot detected. ' + bootHint :
        reason === 'download' ? 'Download mode detected. Waiting for sync. Check adapter TX to board RX if this persists.' :
        'Waiting for download mode. ' + bootHint;
      status(prefix + message);
    };
    loader.notify();
  }
  const board = await detectBoard(loader, boardKey);
  signal.throwIfAborted();
  if (fast) {
    status('Board detected. Testing 921600 baud…');
    const fastReady = await tryFastBaud(loader, board, signal);
    signal.throwIfAborted();
    if (!fastReady) {
      if (port.readable || port.writable) await transport.disconnect();
      signal.throwIfAborted();
      return identify(active, boardKey, false);
    }
  }
  active.baud = fast ? FAST_BAUD : ROM_BAUD;
  return board;
}

$('cancel-wait').onclick = () => {
  if (!session || writing || session.files) return;
  session.controller.abort();
  $('cancel-wait').disabled = true;
  status('Canceling…');
};
$('detect').onclick = () => detect();
$('reuse').onclick = () => { if (savedPort) detect(savedPort); };

async function detect(previous) {
  if (session || $('detect').disabled) return;
  const boardKey = ttl ? model.value : null;
  model.disabled = $('detect').disabled = true;
  $('finish').hidden = $('progress').hidden = true;
  $('transfer').hidden = true;
  if (ttl) rememberAdapter(null);
  status(ttl ? 'Select the USB–TTL adapter.' : 'Select the ESP32 USB Serial/JTAG port.');
  let active;
  try {
    const port = previous?.port || (ttl ? await navigator.serial.requestPort() : await navigator.serial.requestPort({ filters: [
      { usbVendorId: ESPRESSIF_VID, usbProductId: USB_JTAG_SERIAL_PID },
    ] }));
    const info = ttl && port.getInfo();
    if (info && info.usbVendorId === ESPRESSIF_VID && info.usbProductId === USB_JTAG_SERIAL_PID)
      throw new Error('Select the external adapter. For native USB use the standard installer.');
    active = session = { port, controller: new AbortController() };
    $('cancel-wait').hidden = !ttl;
    $('cancel-wait').disabled = false;
    status('Reading chip and flash capacity…');
    if (ttl) $('status').scrollIntoView({ block: 'nearest' });
    const board = await identify(active, boardKey, ttl && !previous?.slow);
    active.controller.signal.throwIfAborted();
    $('cancel-wait').hidden = true;
    active.board = board;
    status('Checking the latest stable release…');
    const release = await latestRelease();
    const files = await prepareInstall(board, release);
    active.controller.signal.throwIfAborted();
    Object.assign(active, { files, release });
    $('chip').textContent = board.chip;
    $('size').textContent = board.size;
    $('model').textContent = board.name;
    $('target').textContent = 'v' + release.version;
    $('install').textContent = 'Install v' + release.version;
    $('install').disabled = true;
    $('confirm').checked = false;
    $('confirm').disabled = $('cancel-install').disabled = false;
    $('detect-row').hidden = true;
    $('ttl-instructions').hidden = true;
    $('detected').hidden = false;
    status((ttl ? active.baud + ' baud · ' : '') + 'Download verified. No firmware has been written.');
    $('confirm').focus();
  } catch (error) {
    if (active && active !== session) return;
    if (active) await close(active, !!active.board);
    else ready();
    if (active?.lost) return status('USB disconnected. Reconnect and detect the board again.', 'error');
    if (active?.controller.signal.aborted) return status('Canceled. No firmware was written.');
    status(error.name === 'NotFoundError' ? 'No port selected. Try again when ready.' :
      error.message + (ttl ? ' Check the selected model, wiring and BOOT sequence.' :
        ' Check the cable and internet connection, then retry.'), 'error');
  }
}
$('confirm').onchange = () => { $('install').disabled = !$('confirm').checked || writing; };
$('cancel-install').onclick = async () => {
  if (!session || writing) return;
  await close(session, true);
  status('Installation canceled. No firmware was written.' + (ttl ? ' Reset the board before reconnecting.' : ''));
};
$('install').onclick = async () => {
  if (!session?.files || writing || !$('confirm').checked) return;
  const active = session;
  writing = true;
  $('install').disabled = $('cancel-install').disabled = $('confirm').disabled = true;
  $('progress').hidden = false;
  $('progress').value = 0;
  const started = performance.now();
  $('transfer').hidden = !ttl;
  $('transfer').textContent = active.baud + ' baud · Preparing flash…';
  status('Writing and verifying firmware… Keep the cable connected and this tab open.');
  if (ttl) $('status').scrollIntoView({ block: 'nearest' });
  try {
    await writeInstall(active.loader, active.board, active.files, (value, detail) => {
      $('progress').value = value;
      if (ttl && detail) $('transfer').textContent = value + '% · ' + active.baud + ' baud · ' + detail;
    });
    if (active.lost) throw new Error('USB disconnected.');
    await close(active, true);
    if (ttl) rememberAdapter(active.port);
    $('transfer').textContent = '100% · ' + active.baud + ' baud · Verified in ' +
      ((performance.now() - started) / 1000).toFixed(1) + ' s';
    $('finish').hidden = false;
    status(ttl ? 'Flash verified. Power off, connect the setup pins' +
      (active.board.key === 'r5' ? ' (same wiring)' : active.board.key === 'c3' ? ' (board TX GPIO0, RX GPIO1)' : ' (board TX GPIO18, RX GPIO19)') +
      ' and restart with BOOT released.' :
      'Flash verified. Restart with BOOT released and check the board starts normally. Use the flight controller USB port for setup.', 'success');
    $('finish').focus();
  } catch (error) {
    await close(active, false);
    $('transfer').hidden = true;
    if (ttl && !active.lost && active.baud === FAST_BAUD) {
      rememberAdapter(active.port, true);
    }
    status('Installation not confirmed. ' + error.message + ' Enter download mode and reinstall before use.', 'error');
  } finally { writing = false; }
};
window.addEventListener('beforeunload', event => {
  if (writing) { event.preventDefault(); event.returnValue = ''; }
});
