export class HttpTransport {
  token = ''; closed = false;
  constructor(fetcher = fetch) { this.fetcher = fetcher; }
  async open(signal = AbortSignal.timeout(3000)) {
    this.closed = false;
    this.token = '';
    let session;
    try {
      const response = await this.fetcher('/session', {cache: 'no-store', signal});
      if (response.ok) session = await response.json();
    } catch { /* A phone may still be reconnecting to the hotspot. */ }
    if (!/^[0-9a-f]{32}$/.test(session?.token))
      throw new Error('Could not start a Wi-Fi session. Join the QuadREC hotspot and reopen the module page.');
    this.token = session.token;
  }
  // One HTTP response is the entire reply. A 403 precedes command handling,
  // so renew the token once within the original request's time budget.
  async write(wire, timeout = 5000) {
    if (this.closed) throw new Error('The Wi-Fi connection is closed.');
    const signal = AbortSignal.timeout(Math.ceil(timeout));
    try {
      for (let attempt = 0; attempt < 2; attempt++) {
        if (!this.token) await this.open(signal);
        const response = await this.fetcher('/api', {method: 'POST', headers: {'Content-Type': 'application/octet-stream', 'X-RotorREC': this.token},
          body: wire, cache: 'no-store', signal});
        if (response.ok) return {bytes: new Uint8Array(await response.arrayBuffer())};
        if (response.status === 403) { this.token = ''; continue; }
        if (response.status === 409)
          return {error: 'Wi-Fi session expired or in use. Close other setup pages and reconnect. A previous session can take 30 seconds to expire.', conflict: true};
        if (response.status === 503) return {error: 'QuadREC is busy or restarting. Stay on its Wi-Fi hotspot.'};
        return {error: 'Wi-Fi request failed (HTTP ' + response.status + ').', retry: response.status === 408 || response.status >= 500};
      }
      return {error: 'Wi-Fi session rejected. Reopen the module page on the QuadREC hotspot.', retry: false};
    } catch (error) {
      if (this.closed) throw error;
      this.token = '';
      return {error: 'Wi-Fi connection lost. Check the QuadREC hotspot.'};
    }
  }
  async close() { this.closed = true; this.token = ''; }
}
