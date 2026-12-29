import { boards, updateBoards, getUpdate, verifiedFile } from './release.mjs';

export const ROM_BAUD = 115200, FAST_BAUD = 921600;

// Leave the adapter open while the user resets just the board. The ROM
// prints the boot reason between probes. esptool flushes it on each SYNC.
export async function waitForBoot(transport, sync, signal, notify) {
  const decoder = new TextDecoder();
  let hint = '', tail = '';
  while (true) {
    signal.throwIfAborted();
    await new Promise(resolve => setTimeout(resolve, 250));
    signal.throwIfAborted();
    const log = tail + decoder.decode(transport.peek().slice(-4096));
    tail = log.slice(-64);
    const reason = /waiting for download|DOWNLOAD_BOOT|DOWNLOAD\(/i.test(log) ? 'download' :
      /invalid header|SPI_FAST_FLASH_BOOT/i.test(log) ? 'normal' : '';
    if (reason && hint !== reason) {
      hint = reason;
      notify(reason);
    }
    try {
      const response = await sync();
      signal.throwIfAborted();
      return response;
    } catch (error) {
      // Only a missing or malformed ROM response is retryable. Stop on a
      // failed port write, closed stream or other transport error.
      if (!/^(No serial data received|Serial data stream stopped|Invalid head of packet|Invalid SLIP escape|invalid response)/i.test(error.message))
        throw error;
    }
  }
}

// The esptool stub must already be running. A failed speed change can leave
// the two ends at different baud rates. Start detection afresh at ROM speed.
export async function tryFastBaud(loader, board, signal) {
  signal.throwIfAborted();
  try {
    await loader.changeBaud();
    signal.throwIfAborted();
    return loader.IS_STUB && loader.transport.baudrate === FAST_BAUD &&
      await loader.detectFlashSize() === board.size;
  } catch {
    signal.throwIfAborted();
    return false;
  }
}

export async function detectBoard(loader, ttlKey = null) {
  const selected = updateBoards.find(b => b.key === ttlKey);
  if (ttlKey !== null && !selected) throw new Error('Select the board model first.');
  await loader.detectChip(selected ? 'no_reset' : 'default_reset', selected ? 1 : 4);
  const board = (selected ? [selected] : boards).find(b =>
    b.chip === loader.chip.CHIP_NAME && b.chipId === loader.chip.IMAGE_CHIP_ID);
  if (!board) throw new Error(selected ? 'Chip does not match ' + selected.name + '.' :
    'This installer only supports the C3-Zero and C6-LCD-1.47.');
  const security = await loader.getSecurityInfo();
  if (loader.secureDownloadMode || security.chipId !== board.chipId || security.flashCryptCnt !== 0 ||
      security.parsedFlags?.SECURE_BOOT_EN !== false || security.parsedFlags?.SECURE_DOWNLOAD_ENABLE !== false)
    throw new Error('Protected or unidentified device. Installation is unavailable.');
  await loader.chip.postConnect?.(loader);
  await loader.runStub();
  if (!loader.IS_STUB || await loader.detectFlashSize() !== board.size)
    throw new Error('Flash capacity does not match ' + board.name + '. Installation stopped.');
  return board;
}

// Layout 1. Never merge the gaps: NVS occupies 0x9000–0xefff.
const layout = [
  ['bootloader.bin', 0, 0x8000],
  ['partitions.bin', 0x8000, 0x1000],
  ['otadata.bin', 0xf000, 0x2000],
  ['app.bin', 0x20000],
];

export async function prepareInstall(board, release) {
  const files = [];
  for (const [name, address, limit = board.capacity] of layout) {
    const data = name === 'app.bin' ? (await getUpdate(release, board)).image :
      await verifiedFile(release, board, name, limit);
    const entry = release.boards[board.id][name];
    if (data.length !== entry?.size || data.length > limit || data.length % 4 ||
        !/^[a-f0-9]{32}$/.test(entry.md5)) throw new Error('Invalid installation file.');
    if (name === 'bootloader.bin' && (data[0] !== 0xe9 || data[12] !== board.chipId || data[13] !== 0))
      throw new Error('Bootloader chip mismatch.');
    files.push({ boardId: board.id, name, address, data, md5: entry.md5 });
  }
  return files;
}

export async function writeInstall(loader, board, files, progress) {
  if (loader.chip.CHIP_NAME !== board.chip || await loader.detectFlashSize() !== board.size ||
      files.length !== layout.length || files.some((f, i) => f.boardId !== board.id || f.address !== layout[i][1] ||
        f.name !== layout[i][0] || !f.data.length || f.data.length > (layout[i][2] || board.capacity)))
    throw new Error('Board or flash layout mismatch. Detect the board again.');
  const total = files.reduce((sum, file) => sum + file.data.length, 0);
  let done = 0;
  for (const file of files) {
    // The release already specifies DIO, flash size and speed in its bootloader.
    // Preserve those bytes and use esptool's device-side checksum after each write.
    let start;
    await loader.writeFlash({
      fileArray: [{ address: file.address, data: file.data }],
      flashSize: 'keep', flashMode: 'keep', flashFreq: 'keep',
      eraseAll: false, compress: true,
      reportProgress: (_, written, length) => {
        // esptool reports compressed payload bytes after each acknowledged
        // block. Use only the application stream for a time estimate.
        if (!written) start = performance.now();
        const percent = Math.floor(99 * (done + file.data.length * written / length) / total);
        let detail = 'Writing ' + file.name;
        if (file.name === 'app.bin' && written && start !== undefined) {
          const rate = written * 1000 / Math.max(1, performance.now() - start);
          detail = (rate / 1024).toFixed(1) + ' KiB/s';
          if (written < length) detail += ' · ~' + Math.ceil((length - written) / rate) + ' s left to transfer';
        }
        progress(percent, detail);
      },
    });
    progress(Math.floor(99 * (done + file.data.length) / total), 'Verifying ' + file.name);
    if (await loader.flashMd5sum(file.address, file.data.length) !== file.md5)
      throw new Error('Flash verification failed for ' + file.name + '.');
    done += file.data.length;
  }
  progress(100);
}
