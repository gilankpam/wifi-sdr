// SPDX-License-Identifier: GPL-2.0-only
// Hosts wsdr_web.wasm (web/wsdr_web.cpp). The module's main thread is this worker: it serves libusb's proxied
// WebUSB calls and the stream's bulk-IN reads (wsdr_bulkin.js), so it never blocks.
// Page -> worker: {t:'cmd', text}. Worker -> page: {t:'ready'}, {t:'fatal', msg}, {t:'ev', json}, {t:'log', text}.
import createWsdr from './wsdr_web.js';
import { wsdrBulkIn } from './wsdr_bulkin.js';

const queue = [];
let mod = null;
const log = (text) => self.postMessage({ t: 'log', text });
const handle = (m) => {
  if (m.t !== 'cmd') return;
  const p = mod.stringToNewUTF8(m.text);
  mod._wsdr_cmd(p);
  mod._free(p);
};
self.onmessage = ({ data }) => (mod ? handle(data) : queue.push(data));

try {
  let M = null;
  const m = await createWsdr({
    ...wsdrBulkIn(() => M, log),
    onEvent: (json) => self.postMessage({ t: 'ev', json }),
    print: log,
    printErr: log,
  });
  M = m;
  m._wsdr_init();
  mod = m;
  self.postMessage({ t: 'ready' });
  for (const q of queue.splice(0)) handle(q);
} catch (e) {
  self.postMessage({ t: 'fatal', msg: String(e?.message ?? e) });
}
