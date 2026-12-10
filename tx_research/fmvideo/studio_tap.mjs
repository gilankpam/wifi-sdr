// Drive the running wsdr-studio view A: open 8812BU at bus 2 port 1, ch 161 20 MS/s, video tap. Stays connected SECS s.
import { readFileSync } from 'node:fs';
import os from 'node:os';
const secs = Number(process.argv[2] || 60), tapHz = Number(process.argv[3] || 5804.936e6), gain = process.argv[4];
const inst = `${process.env.XDG_RUNTIME_DIR || `${os.homedir()}/.cache`}/wsdr-studio/instance`;
const [, port, token] = readFileSync(inst, 'utf8').trim().split(' ');
const ws = new WebSocket(`ws://127.0.0.1:${port}/ws?t=${token}`);
ws.binaryType = 'arraybuffer';
let id = 1; const pend = new Map(); let lastTap = '';
ws.onmessage = (m) => {
  if (m.data instanceof ArrayBuffer) return;
  const e = JSON.parse(m.data);
  if (e.id && pend.has(e.id)) { pend.get(e.id)(e); pend.delete(e.id); return; }
  if (e.slot === 1) return;
  if (e.type === 'tap') { const s = JSON.stringify(e); if (s !== lastTap) { console.log(new Date().toISOString().slice(11, 19), 'TAP', s.slice(0, 300)); lastTap = s; } }
  if (e.type === 'caps' || e.type === 'error') console.log('EV', JSON.stringify(e).slice(0, 300));
};
const req = (cmd, a = {}) => new Promise((r) => { const i = id++; pend.set(i, r); ws.send(JSON.stringify({ cmd, id: i, ...a })); });
await new Promise((r) => (ws.onopen = r));
console.log('open ->', JSON.stringify(await req('open', { pid: 0xb812, bus: 2, port: '1', freq: 5805e6, rate_sel: 2 })));
await new Promise((r) => setTimeout(r, 3000));
if (gain) console.log('set ->', JSON.stringify(await req('set', { gain_db: Number(gain) })));
console.log('tap ->', JSON.stringify(await req('tap', { kind: 'video', freq: tapHz })));
console.log('READY'); 
await new Promise((r) => setTimeout(r, secs * 1000));
ws.close(); process.exit(0);
