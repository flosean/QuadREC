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
    if (this.baudRate && this.error) throw this.error;
    if (this.baudRate === baudRate && !this.error) return;
    if (this.baudRate) await this.close();
    await this.open(baudRate);
  }
  disconnected(error = new Error('USB disconnected. Reconnect and check the device before retrying.')) {
    if (this.error) return;
    this.error = error;
    if (this.waiter) this.waiter(new Uint8Array());
    this.onDisconnect?.();
  }
  async receive() {
    try {
      while (true) {
        const { value, done } = await this.reader.read(); if (done) break;
        if (this.waiter) this.waiter(value);
        else { this.queue.push(value); this.bytes += value.length; if (this.bytes > 65536) throw new Error('Serial receive buffer full. Reconnect to continue.'); }
      }
      this.disconnected();
    } catch (error) { this.disconnected(error); }
    finally { this.waiter?.(new Uint8Array()); this.reader.releaseLock(); }
  }
  clear() { this.queue = []; this.bytes = 0; }
  async read(timeout = 100) {
    if (this.error) throw this.error;
    if (this.queue.length) { const value = this.queue.shift(); this.bytes -= value.length; return value; }
    if (this.waiter) throw new Error('A serial read is already in progress.');
    return new Promise(resolve => {
      const finish = value => { clearTimeout(timer); this.waiter = null; resolve(value); };
      const timer = setTimeout(() => finish(new Uint8Array()), timeout);
      this.waiter = finish;
    });
  }
  async write(bytes) {
    if (this.error) throw this.error;
    let timer;
    try {
      const timeout = new Promise((_, reject) => {
        // A failed write ends this stream. Only a missing reply can be retried.
        timer = setTimeout(() => reject(new Error('Serial write timed out. Reconnect USB and check the device before retrying.')), 3000);
      });
      await Promise.race([this.writer.write(bytes), timeout]);
    } catch (error) { this.error = error; throw error; }
    finally { clearTimeout(timer); }
  }
  async close() {
    // After a device failure, native shutdown can stall indefinitely. Release
    // both JS locks, but only wait for native cleanup on a normal close/reopen.
    const failed = !!this.error;
    this.error ||= new Error('The serial port is closed.');
    const canceled = this.reader?.cancel().catch(() => {});
    if (!failed) await canceled;
    if (this.pump) await this.pump;
    else this.reader?.releaseLock();
    if (this.writer) {
      const aborted = this.writer.abort().catch(() => {});
      this.writer.releaseLock();
      if (!failed) await aborted;
    }
    this.reader = this.writer = this.pump = this.baudRate = null;
    const closed = this.port.close().catch(() => {});
    this.clear();
    if (!failed) await closed;
  }
}
