import { ESPLoader, Transport, ESPRESSIF_VID, USB_JTAG_SERIAL_PID } from './esptool.js';
import { latestRelease, updateBoards } from './release.mjs';
import { detectBoard, prepareInstall, writeInstall } from './flash.mjs';

const $ = id => document.getElementById(id);
let session, writing = false;
const supported = isSecureContext && !!navigator.serial;
const ttl = new URLSearchParams(location.search).get('transport') === 'ttl';
const model = $('ttl-model');

function ready() {
  model.disabled = false;
  $('detect').disabled = !supported || (ttl && !model.value);
}

if (ttl) {
  document.querySelector('.masthead a[href="index.html"]').href = './?transport=ttl';
  $('native-setup').hidden = true;
  $('ttl-setup').hidden = false;
  $('install-title').textContent = 'Flash via USB–TTL';
  $('detect').textContent = 'Select USB–TTL adapter';
  $('finish').href = './?transport=ttl';
  $('finish').textContent = 'Connect via USB–TTL →';
  $('detect-help').textContent = 'Check the chip’s download pins, TX/RX crossing, ground and board power. Repeat the BOOT sequence before selecting the adapter again.';
  for (const board of updateBoards) model.add(new Option(board.name + ' · ' + board.size, board.key));
  model.onchange = () => {
    const board = updateBoards.find(b => b.key === model.value);
    $('ttl-instructions').hidden = !board;
    $('progress').hidden = $('finish').hidden = true;
    if (board) {
      // ROM UART0 pins are fixed, even when the running app uses another UART.
      const [tx, rx] = board.chip === 'ESP32-C6' ? [16, 17] : [21, 20];
      $('rom-pins').textContent = 'Adapter RX ← GPIO' + tx + ' (TX), adapter TX → GPIO' + rx + ' (RX), GND to GND.';
      if (supported) status('Enter download mode before selecting the adapter.');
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
  if (reset && !ttl) await active.loader.after('hard_reset').catch(() => {});
  if (active.port.readable || active.port.writable) await active.transport.disconnect().catch(() => {});
  $('detect-row').hidden = false;
  ready();
}

if (supported) {
  ready();
  status(ttl ? 'Select your board to see the download pins.' : 'Connect the ESP32 with a USB data cable, then select its USB Serial/JTAG port.');
  navigator.serial.addEventListener('disconnect', event => {
    if (!session || (session.port !== event.target && session.port !== event.port)) return;
    session.lost = true;
    if (!writing) {
      close(session, false);
      status('USB disconnected. Reconnect and detect the board again.', 'error');
    }
  });
}
$('detect').onclick = async () => {
  if (session || $('detect').disabled) return;
  const boardKey = ttl ? model.value : null;
  model.disabled = $('detect').disabled = true;
  $('finish').hidden = $('progress').hidden = true;
  status(ttl ? 'Select the USB–TTL adapter.' : 'Select the ESP32 USB Serial/JTAG port.');
  let active;
  try {
    const port = ttl ? await navigator.serial.requestPort() : await navigator.serial.requestPort({ filters: [
      { usbVendorId: ESPRESSIF_VID, usbProductId: USB_JTAG_SERIAL_PID },
    ] });
    const info = ttl && port.getInfo();
    if (info && info.usbVendorId === ESPRESSIF_VID && info.usbProductId === USB_JTAG_SERIAL_PID)
      throw new Error('Select the external adapter. For native USB use the standard installer.');
    const transport = new Transport(port);
    const loader = new ESPLoader({ transport, baudrate: 115200, romBaudrate: 115200,
      terminal: { clean() {}, writeLine() {}, write() {} } });
    active = session = { port, transport, loader };
    status('Reading chip and flash capacity…');
    const board = await detectBoard(loader, boardKey);
    if (session !== active) return;
    active.board = board;
    status('Checking the latest stable release…');
    const release = await latestRelease();
    const files = await prepareInstall(board, release);
    if (session !== active) return;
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
    $('detected').hidden = false;
    status('Download verified. No firmware has been written.');
    $('confirm').focus();
  } catch (error) {
    if (active && active !== session) return;
    if (active) await close(active, !!active.board);
    else ready();
    status(error.name === 'NotFoundError' ? 'No port selected. Try again when ready.' :
      error.message + (ttl ? ' Check the selected model, wiring and BOOT sequence.' :
        ' Check the cable and internet connection, then retry.'), 'error');
  }
};
$('confirm').onchange = () => { $('install').disabled = !$('confirm').checked || writing; };
$('cancel-install').onclick = async () => {
  if (!session || writing) return;
  await close(session, true);
  status('Installation canceled. No firmware was written.');
};
$('install').onclick = async () => {
  if (!session?.files || writing || !$('confirm').checked) return;
  const active = session;
  writing = true;
  $('install').disabled = $('cancel-install').disabled = $('confirm').disabled = true;
  $('progress').hidden = false;
  $('progress').value = 0;
  status('Writing and verifying firmware… Keep the cable connected and this tab open.');
  try {
    await writeInstall(active.loader, active.board, active.files, value => { $('progress').value = value; });
    if (active.lost) throw new Error('USB disconnected.');
    await close(active, true);
    $('finish').hidden = false;
    status(ttl ? 'Flash verified. Power off, connect the setup pins' +
      (active.board.key === 'r5' ? ' (same wiring)' : active.board.key === 'c3' ? ' (board TX GPIO0, RX GPIO1)' : ' (board TX GPIO18, RX GPIO19)') +
      ' and restart with BOOT released.' :
      'Flash verified. Restart with BOOT released and check the board starts normally. Use the flight controller USB port for setup.', 'success');
    $('finish').focus();
  } catch (error) {
    await close(active, false);
    status('Installation not confirmed. ' + error.message + ' Enter download mode and reinstall before use.', 'error');
  } finally { writing = false; }
};
window.addEventListener('beforeunload', event => {
  if (writing) { event.preventDefault(); event.returnValue = ''; }
});
