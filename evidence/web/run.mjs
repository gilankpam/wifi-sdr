// Drive the wifi-sdr web page in Playwright's Chromium: open the adapter at RATE/FREQ, run SECONDS, print the
// status lines and a summary. The adapter is pre-granted by policy, so no chooser opens: Playwright's Chromium is
// Chrome for Testing, which reads /etc/opt/chrome_for_testing/policies/managed/*.json (policy.json here).
// PLAYWRIGHT_FROM: a directory whose node_modules has playwright. DEPTH: open's depth (0: the default).
//   node run.mjs RATE FREQ_HZ SECONDS [url] [then-rate] [stall MS:EVERY]   (then-rate: a set() halfway through)
import { createRequire } from 'node:module';
const require = createRequire(process.env.PLAYWRIGHT_FROM ? process.env.PLAYWRIGHT_FROM + '/' : import.meta.url);
const { chromium } = require('playwright');
const [rate = '2', freq = '5190e6', secs = '20', url = 'http://localhost:8093/', then = '', stall = ''] = process.argv.slice(2);
const browser = await chromium.launch({ headless: true, channel: 'chromium', args: ['--enable-features=WebAssemblyJSPI'] });
const page = await browser.newPage();
page.on('console', (m) => { if (m.type() === 'error') console.log('console:', m.text()); });
page.on('pageerror', (e) => console.log('pageerror:', e.message));
await page.goto(url);
await page.waitForFunction(() => window.wsdr?.ready, null, { timeout: 30000 });
console.log('isolated', await page.evaluate(() => crossOriginIsolated), 'devices', await page.evaluate(async () => (await navigator.usb.getDevices()).map((d) => d.productId.toString(16))));
if (stall) await page.evaluate((x) => window.wsdr.cmd(`stall ${x.replace(':', ' ')}`), stall);
await page.evaluate(([r, f, d]) => window.wsdr.cmd(`open ${r} ${Number(f)} ${d}`), [rate, freq, process.env.DEPTH || '0']);
const t0 = Date.now();
let seen = 0, setDone = false;
while (Date.now() - t0 < Number(secs) * 1000 + 15000) {
  await page.waitForTimeout(500);
  const ev = await page.evaluate((n) => window.wsdr.events.slice(n), seen);
  seen += ev.length;
  for (const e of ev) console.log(JSON.stringify(e));
  const st = (await page.evaluate(() => window.wsdr.events.filter((e) => e.ev === 'status'))).at(-1);
  if (then && !setDone && st && st.t > Number(secs) / 2) { setDone = true; await page.evaluate(([r, f]) => window.wsdr.cmd(`set ${r} ${Number(f)}`), [then, freq]); console.log('-- set rate', then); }
  if (st && st.t >= Number(secs)) break;
  if (ev.some((e) => e.ev === 'error')) break;
}
const logs = await page.evaluate(() => [...document.querySelectorAll('#log div')].map((d) => d.textContent).reverse());
console.log('-- page log:\n' + logs.join('\n'));
console.log('-- warnings:\n' + (await page.evaluate(() => window.wsdr.logs.filter((t) => /usbfs|warn|short/i.test(t)))).join('\n'));
await page.evaluate(() => window.wsdr.cmd('close'));
await page.waitForTimeout(1500);
await browser.close();
