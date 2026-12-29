import { TimeoutError } from './protocol.mjs';

// One reader owns the stream. Request timeouts never leave a second reader pending.
export class SerialTransport {
  constructor(port) { this.port = port; this.queue = []; this.bytes = 0; this.error = null; this.waiter = null; }
  async open(baudRate = 115200) {
    await this.port.open({ baudRate, dataBits: 8, stopBits: 1, parity: 'none', flowControl: 'none', bufferSize: 8192 });
    try {
      this.error = null;
      await this.port.setSignals({ dataTerminalReady: false, requestToSend: false });
      this.reader = this.port.readable.getReader(); this.writer = this.port.writable.getWriter(); this.pump = this.receive();
      this.baudRate = baudRate;
    } catch (error) { await this.close(); throw error; }
  }
  async reopen(baudRate) {
    // Web Serial sets line coding at open. Keep the same authorized device.
    if (this.baudRate === baudRate && !this.error) return;
    if (this.baudRate) await this.close();
    await this.open(baudRate);
  }
  async receive() {
    try {
      while (true) {
        const { value, done } = await this.reader.read(); if (done) break;
        if (this.waiter) { const resolve = this.waiter; this.waiter = null; resolve(value); }
        else { this.queue.push(value); this.bytes += value.length; if (this.bytes > 65536) throw new Error('Serial receive buffer full. Reconnect to continue.'); }
      }
      this.error ||= new Error('The serial port is closed.');
    } catch (error) { this.error = error; }
    finally { if (this.waiter) { const resolve = this.waiter; this.waiter = null; resolve(new Uint8Array()); } this.reader.releaseLock(); }
  }
  clear() { this.queue = []; this.bytes = 0; }
  async read(timeout = 100) {
    if (this.error) throw this.error;
    if (this.queue.length) { const value = this.queue.shift(); this.bytes -= value.length; return value; }
    if (this.waiter) throw new Error('A serial read is already in progress.');
    return new Promise(resolve => {
      const finish = value => { clearTimeout(timer); resolve(value); };
      const timer = setTimeout(() => { if (this.waiter === finish) this.waiter = null; resolve(new Uint8Array()); }, timeout);
      this.waiter = finish;
    });
  }
  async write(bytes) {
    if (this.error) throw this.error;
    let timer;
    try {
      await Promise.race([this.writer.write(bytes), new Promise((_, reject) => { timer = setTimeout(() => reject(new TimeoutError('Serial write timed out. Reconnect to continue.')), 3000); })]);
    } catch (error) { this.error = error; throw error; }
    finally { clearTimeout(timer); }
  }
  async close() {
    if (this.reader) await this.reader.cancel().catch(() => {});
    if (this.pump) await this.pump;
    else this.reader?.releaseLock();
    if (this.writer) { await this.writer.abort().catch(() => {}); this.writer.releaseLock(); }
    this.reader = this.writer = this.pump = this.baudRate = null;
    await this.port.close().catch(() => {}); this.clear();
  }
}
