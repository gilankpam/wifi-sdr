import { readFileSync } from 'node:fs'; import os from 'node:os';
const inst = `${process.env.XDG_RUNTIME_DIR || `${os.homedir()}/.cache`}/wsdr-studio/instance`;
const [, port, token] = readFileSync(inst, 'utf8').trim().split(' ');
const ws = new WebSocket(`ws://127.0.0.1:${port}/ws?t=${token}`);
await new Promise((r) => (ws.onopen = r));
const args = JSON.parse(process.argv[3] || '{}');
ws.onmessage = (m) => { if (typeof m.data === 'string') { const e = JSON.parse(m.data); if (e.id === 1) { console.log(JSON.stringify(e)); process.exit(0); } } };
ws.send(JSON.stringify({ cmd: process.argv[2], id: 1, ...args }));
setTimeout(() => process.exit(1), 5000);
