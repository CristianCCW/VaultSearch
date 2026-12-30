// Takes the README picture from a running demo: node --experimental-websocket tools/picture.mjs OUT.png [QUESTION] [WIDTH]
// Start the demo first with --port 8123. Needs Windows Edge.
import {spawn} from 'node:child_process';
import {mkdtempSync, readFileSync, writeFileSync} from 'node:fs';
import {once} from 'node:events';
import {join, resolve} from 'node:path';
import {setTimeout as delay} from 'node:timers/promises';
const [out, question = 'What do engineers earn here?', width = '1100'] = process.argv.slice(2);
const profile = mkdtempSync(join(resolve('build-direct'), 'picture-'));
const edge = join(process.env['ProgramFiles(x86)'], 'Microsoft', 'Edge', 'Application', 'msedge.exe');
const browser = spawn(edge, ['--headless=new', '--user-data-dir=' + profile, '--no-first-run', '--disable-extensions', '--disable-sync',
  '--disable-gpu', '--hide-scrollbars', '--remote-debugging-port=0', 'about:blank'], {windowsHide: true, stdio: 'ignore'});
try {
  let port;
  for (let i = 0; i < 100 && !port; i++) {
    await delay(150);
    try { port = Number(readFileSync(join(profile, 'DevToolsActivePort'), 'utf8').split('\n')[0]); } catch {}
  }
  const tabs = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  const ws = new WebSocket(tabs.find((t) => t.type === 'page').webSocketDebuggerUrl);
  await once(ws, 'open');
  let seq = 0;
  const pending = new Map();
  ws.onmessage = (e) => { const m = JSON.parse(e.data); pending.get(m.id)?.(m.result ?? m); pending.delete(m.id); };
  const send = (method, params = {}) => new Promise((ok) => { pending.set(++seq, ok); ws.send(JSON.stringify({id: seq, method, params})); });
  const js = async (expression) => (await send('Runtime.evaluate', {expression, returnByValue: true, awaitPromise: true})).result?.value;
  const until = async (condition) => { for (let i = 0; i < 100 && !(await js(`Boolean(${condition})`)); i++) await delay(100); };
  await send('Emulation.setDeviceMetricsOverride', {width: +width, height: 1400, deviceScaleFactor: 2, mobile: false});
  await send('Page.navigate', {url: 'http://127.0.0.1:8123/'});
  await until('document.querySelector("#compare-open")?.offsetParent');
  await js(`document.querySelector("#compare-query").value = ${JSON.stringify(question)}; document.querySelector("#compare-open").click()`);
  await until('document.querySelectorAll("#compare li").length > 5 && !document.querySelector("#compare-status").textContent');
  await js('document.activeElement.blur(); window.scrollTo(0, 0)');
  await delay(300);
  // From the title to the end of both lists.
  const clip = await js(`(() => {
    const top = document.querySelector('#compare-title').getBoundingClientRect(), main = document.querySelector('#compare').getBoundingClientRect();
    const end = Math.max(...[...document.querySelectorAll('#compare *')].map((e) => e.getBoundingClientRect().bottom));
    return {x: main.x, y: top.y - 16, width: main.width, height: Math.min(end, 1390) - top.y + 32, scale: 1};
  })()`);
  writeFileSync(out, Buffer.from((await send('Page.captureScreenshot', {format: 'png', clip})).data, 'base64'));
  console.log('wrote', out);
} finally { browser.kill(); }
