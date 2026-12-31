import test from 'node:test';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { join } from 'node:path';
import { createHash } from 'node:crypto';
import { boards, updateBoards, compareVersion, latestRelease, getUpdate } from '../tools/web-installer/release.mjs';
import { detectBoard, prepareInstall, writeInstall, waitForBoot, tryFastBaud } from '../tools/web-installer/flash.mjs';
import { Client } from '../tools/web-configurator/protocol.mjs';

function mockLoader(board) {
  return {
    chip: { CHIP_NAME: board.chip, IMAGE_CHIP_ID: board.chipId },
    async detectChip(mode) { this.mode = mode; },
    async getSecurityInfo() {
      return { chipId: board.chipId, flashCryptCnt: 0,
        parsedFlags: { SECURE_BOOT_EN: false, SECURE_DOWNLOAD_ENABLE: false } };
    },
    async runStub() { this.IS_STUB = true; },
    async detectFlashSize() { return board.size; },
    writes: [],
    async writeFlash({ eraseAll, flashSize, fileArray, reportProgress }) {
      assert.equal(eraseAll, false);
      assert.equal(flashSize, 'keep');
      reportProgress(0, 0, 4096);
      reportProgress(0, 1024, 4096);
      reportProgress(0, 4096, 4096);
      this.writes.push(...fileArray);
    },
    async flashMd5sum(address, length) {
      const last = this.writes.at(-1);
      assert.equal(address, last.address);
      assert.equal(length, last.data.length);
      return createHash('md5').update(last.data).digest('hex');
    },
  };
}

test('only offer an upgrade to a newer stable release', () => {
  assert.equal(compareVersion('1.9.0', '1.10.0'), -1);
  assert.equal(compareVersion('2.0.0', '1.9.0'), 1);
  assert.equal(compareVersion('1.3.0', '1.3.0'), 0);
  for (const v of ['1.1.0-dev', 'v1.0', '1.3.0+local', '../1.3.0', '1.3.0-custom',
    '1.3.0-rc.', '1.3.0-rc.1.local', '1.3.0-rc.1.att.', '1.3.0-rc.01', '1.3.0-rc.1+local'])
    assert.equal(compareVersion(v, '1.3.0'), null);
});

test('installed Flight test builds upgrade to the matching or newer stable release only', () => {
  for (const v of ['2.0.1-rc.1', '2.0.1-rc.7.att.2', '2.0.1-idtest.1', '2.0.1-beta.1',
    '2.0.1-alpha.2', '2.0.1-test.1', '2.0.0-a2diag.4', '1.5.6-rc1'])
    assert.equal(compareVersion(v, '2.0.1'), -1, v);
  assert.equal(compareVersion('2.0.2-rc.1', '2.0.1'), 1);
  assert.equal(compareVersion('2.10.0-rc.1', '2.9.0'), 1);
  assert.equal(compareVersion('2.0.1-rc.1', '2.0.1-rc.2'), null);
  assert.equal(compareVersion('2.0.1', '2.0.2-rc.1'), null);
});

test('unsupported chips, protected chips and wrong flash sizes cannot reach a write', async () => {
  for (const change of [{ chip: { CHIP_NAME: 'ESP32-S3', IMAGE_CHIP_ID: 9 } },
    { detectFlashSize: async () => '8MB' }, { secureDownloadMode: true },
    { getSecurityInfo: async () => ({ flashCryptCnt: 1, chipId: 5 }) },
    { getSecurityInfo: async () => ({ flashCryptCnt: 0, chipId: 5, parsedFlags: { SECURE_BOOT_EN: true } }) }]) {
    const loader = Object.assign(mockLoader(boards[0]), change);
    await assert.rejects(detectBoard(loader));
    await assert.rejects(detectBoard(loader, 'r5'));
    assert.deepEqual(loader.writes, []);
  }
});

test('TTL requires an explicit compatible board, manual boot and matching capacity', async () => {
  const c3 = mockLoader(boards[0]);
  for (const invalid of ['', 'auto', 'r4', 'remote']) await assert.rejects(detectBoard(c3, invalid), /Select/);
  assert.equal(c3.mode, undefined);
  await assert.rejects(detectBoard(c3, 'c6'), /Chip/);
  const c6 = mockLoader(boards[1]);
  await assert.rejects(detectBoard(c6, 'r5'), /Chip/);
  c6.detectFlashSize = async () => '4MB';
  await assert.rejects(detectBoard(c6, 'c6'), /capacity/);
  for (const board of updateBoards) {
    const loader = mockLoader(board);
    assert.equal(await detectBoard(loader, board.key), board);
    assert.equal(loader.mode, 'no_reset');
    assert.deepEqual(loader.writes, []);
  }
  assert.equal(await detectBoard(c3), boards[0]);
  assert.equal(c3.mode, 'default_reset');
});

test('TTL waits through normal boot, handles split logs and resumes on ROM sync', async () => {
  const messages = ['invalid hea', 'der: 0xffffffff', 'SPI_FAST_FLASH_BOOT', 'waiting for download'];
  const transport = { peek: () => new TextEncoder().encode(messages.shift()) };
  const hints = [];
  const result = await waitForBoot(transport, async () => {
    if (messages.length) throw new Error('Invalid head of packet (0x6E)');
    return 'ROM';
  }, new AbortController().signal, hint => hints.push(hint));
  assert.equal(result, 'ROM');
  assert.deepEqual(hints, ['normal', 'download']);
});

test('TTL stops on cancel or failed serial write', async () => {
  const controller = new AbortController();
  const transport = { peek: () => new Uint8Array() };
  const error = async () => { throw new Error('Serial port closed'); };
  await assert.rejects(waitForBoot(transport, error, controller.signal, assert.fail), /Serial port closed/);
  const pending = waitForBoot(transport, assert.fail, controller.signal, assert.fail);
  controller.abort();
  await assert.rejects(pending, { name: 'AbortError' });
});

test('TTL fast mode requires a live stub, 921600 baud and verified capacity before writing', async () => {
  const board = boards[0], signal = new AbortController().signal;
  const loader = { ...mockLoader(board), transport: { baudrate: 921600 }, IS_STUB: true, async changeBaud() {} };
  assert.equal(await tryFastBaud(loader, board, signal), true);
  for (const changes of [{ IS_STUB: false }, { transport: { baudrate: 115200 } },
    { changeBaud: async () => { throw new Error('Unsupported speed'); } },
    { detectFlashSize: async () => '8MB' }]) {
    assert.equal(await tryFastBaud({ ...loader, ...changes }, board, signal), false);
  }
  assert.deepEqual(loader.writes, []);
});

test('reject changed device state before the automatic update begins', async () => {
  const client = new Client(null);
  const info = { board: boards[0].id, capacity: 100, protocol: 1, layout: 1, version: '1.2.0', elf_sha256: 'old' };
  const pkg = { metadata: { ...info, version: '1.3.0' }, image: new Uint8Array(32) };
  for (const changes of [{ capacity: 200 }, { version: '1.4.0' }, { camera_busy: true }, { reset_pending: 1 }, { elf_sha256: 'new' }]) {
    client.info = async () => ({ ...info, ...changes });
    await assert.rejects(client.update(pkg, undefined, undefined, info), /status changed/);
  }
});

const site = process.env.ROTORREC_PAGES;
test('QuadREC Mini C3 has a stable name across PCB revisions and requires explicit selection', () => {
  const mini = updateBoards.find(b => b.id === 'rotorrec_c3_mini_r4');
  assert.equal(mini.name, 'QuadREC Mini C3');
  assert.ok(!boards.includes(mini));
});

test('Mini C3 OTA uses the Mini R4 protocol identity and stays outside USB detection', { skip: !site }, async t => {
  const r5 = updateBoards.find(b => b.key === 'r5');
  assert.equal(r5.id, 'rotorrec_c3_mini_r4');
  assert.ok(!boards.includes(r5));
  let corrupt = false;
  t.mock.method(globalThis, 'fetch', async url => {
    const path = url.pathname.split('/firmware/')[1];
    assert.ok(path && !path.includes('..'));
    const data = await readFile(join(site, 'firmware', path));
    if (corrupt) data[64] ^= 1;
    return new Response(data);
  });
  const release = await latestRelease();
  if (compareVersion(release.version, '1.5.6') < 0) return;
  assert.deepEqual(Object.keys(release.boards[r5.id]).sort(), Object.keys(release.boards[boards[0].id]).sort());
  const pkg = await getUpdate(release, r5);
  assert.equal(pkg.metadata.board, r5.id);
  assert.equal(pkg.metadata.elf_sha256, release.boards[r5.id].elf_sha256);
  const loader = mockLoader(r5);
  const files = await prepareInstall(await detectBoard(loader, 'r5'), release);
  await assert.rejects(writeInstall(loader, boards[0], files, () => {}), /mismatch/);
  assert.deepEqual(loader.writes, []);
  await writeInstall(loader, r5, files, () => {});
  assert.deepEqual(loader.writes.map(f => f.address), [0, 0x8000, 0xf000, 0x20000]);
  assert.deepEqual(loader.writes.at(-1).data, pkg.image);
  const other = structuredClone(release);
  other.boards[r5.id].elf_sha256 = '0'.repeat(64);
  await assert.rejects(getUpdate(other, r5), /Unexpected firmware version/);
  corrupt = true;
  await assert.rejects(getUpdate(release, r5), /verification failed/);
});

for (const board of boards) {
  test(board.key + ' release files, USB layout, readback and corruption handling', { skip: !site }, async t => {
    let corrupt = false;
    t.mock.method(globalThis, 'fetch', async url => {
      const path = url.pathname.split('/firmware/')[1];
      assert(path && !path.includes('..'));
      const data = await readFile(join(site, 'firmware', path));
      if (corrupt) data[64] ^= 1;
      return new Response(data);
    });
    const loader = mockLoader(board);
    assert.equal(await detectBoard(loader), board);
    const release = await latestRelease();
    const pkg = await getUpdate(release, board);
    assert.equal(pkg.metadata.product, 'RotorREC'); // Stable protocol v1 identity.
    assert.equal(pkg.metadata.board, board.id);
    assert.equal(pkg.metadata.elf_sha256, release.boards[board.id].elf_sha256);
    const files = await prepareInstall(board, release);
    assert.deepEqual(loader.writes, []);
    const progress = [], details = [];
    await writeInstall(loader, board, files, (n, detail) => { progress.push(n); details.push(detail); });
    assert.ok(details.some(d => /KiB\/s.*s left to transfer/.test(d)));
    assert.equal(details.at(-2), 'Verifying app.bin');
    assert.deepEqual(progress, [...progress].sort((a, b) => a - b));
    assert.deepEqual(loader.writes.map(f => f.address), [0, 0x8000, 0xf000, 0x20000]);
    assert.equal(progress.at(-1), 100);
    assert.deepEqual(loader.writes.at(-1).data, pkg.image);
    loader.writes = [];
    loader.flashMd5sum = async () => 'bad';
    await assert.rejects(writeInstall(loader, board, files, () => {}), /verification failed/);
    assert.equal(loader.writes.length, 1);
    await assert.rejects(writeInstall(loader, board, files.reverse(), () => {}), /layout/);
    corrupt = true;
    await assert.rejects(getUpdate(release, board), /verification failed/);
    await assert.rejects(prepareInstall(board, release), /verification failed/);
  });
}
