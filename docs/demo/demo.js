// Loads the program and its files, then shows its usual pages. Their requests go to the program in worker.js, not to a network.
const $ = (id) => document.getElementById(id);
const local = ["localhost", "127.0.0.1"].includes(location.hostname);  // python -m http.server in the clone, then /docs/demo/
const files = await (await fetch("files.json")).json();
const total = files.list.reduce((sum, f) => sum + f.size, 0), mb = (bytes) => Math.round(bytes / 1e6);

const worker = new Worker("worker.js"), waiting = new Map();
let asked = 0;
worker.onmessage = ({ data }) => {
  const { resolve, reject } = waiting.get(data.id);
  waiting.delete(data.id);
  data.error === undefined ? resolve(data.answer) : reject(new Error(data.error));
};
worker.onerror = () => { for (const w of waiting.values()) w.reject(new Error("The program stopped.")); waiting.clear(); };
const tell = (what, value, transfer = []) => new Promise((resolve, reject) => {
  waiting.set(++asked, { resolve, reject });
  worker.postMessage({ id: asked, what, value }, transfer);
});

let cache = null;
try { cache = await caches.open("vaultsearch-demo"); } catch { /* private window: load again next time */ }
const key = (f) => new URL("cached/" + f.sha256, location).href;
const have = await Promise.all(files.list.map((f) => cache?.match(key(f)).catch(() => undefined)));
const missing = files.list.reduce((sum, f, i) => sum + (have[i] ? 0 : f.size), 0);
$("load").hidden = false;
$("state").textContent = missing ? `${mb(missing)} MB, mostly language models. Your browser keeps them for the next visit.` : "Already loaded on an earlier visit.";

async function download(f, i, onBytes) {
  let bytes;
  if (have[i]) {
    bytes = await have[i].arrayBuffer();
  } else {
    const res = await fetch((local ? "../../" : files.from) + f.path);
    if (!res.ok) throw new Error(`${f.path}: ${res.status}`);
    const all = new Uint8Array(f.size), reader = res.body.getReader();
    let at = 0;
    for (let part; !(part = await reader.read()).done; at += part.value.length) {
      if (at + part.value.length > f.size) throw new Error(f.path + " is not the expected file");
      all.set(part.value, at);
      onBytes(part.value.length);
    }
    bytes = all.buffer;
  }
  const digest = [...new Uint8Array(await crypto.subtle.digest("SHA-256", bytes))].map((b) => b.toString(16).padStart(2, "0")).join("");
  if (digest !== f.sha256) {
    await cache?.delete(key(f));
    throw new Error(f.path + " is not the expected file");
  }
  if (!have[i]) try { await cache?.put(key(f), new Response(bytes)); } catch { /* no room: load again next time */ }
  await tell("file", { path: f.path, bytes }, [bytes]);
}

async function load() {
  $("load").hidden = true;
  $("progress").hidden = false;
  try {
    $("state").textContent = "Preparing the program…";
    try { await tell("compile"); }
    catch { throw new Error("This browser is too old for the demo. A version of Chrome, Edge, Firefox or Safari from 2023 or later works."); }
    let done = total - missing;
    $("progress").max = total;
    const step = (n) => {
      done += n;
      $("progress").value = done;
      $("state").textContent = `Loading ${mb(done)} of ${mb(total)} MB…`;
    };
    step(0);
    await Promise.all(files.list.map((f, i) => download(f, i, step)));
    $("progress").removeAttribute("value");
    $("state").textContent = "Building the encrypted vault…";
    await tell("start");
    await open();
  } catch (e) {
    $("progress").hidden = true;
    $("load").hidden = false;
    $("load").textContent = "Try again";
    $("state").textContent = e.message === "Failed to fetch" ? "The files could not be loaded. Check the connection." : e.message;
  }
}

// One HTTP request as text. The program answers as it would over a network, cookie included.
let cookie = "";
async function request(path, { method = "GET", headers = {}, body = "" } = {}) {
  const lines = [`${method} ${path} HTTP/1.1`, "Host: localhost:8080", `Content-Length: ${new TextEncoder().encode(body).length}`,
    ...Object.entries(headers).map(([k, v]) => `${k}: ${v}`), ...(cookie ? ["Cookie: " + cookie] : [])];
  const answer = await tell("request", lines.join("\r\n") + "\r\n\r\n" + body);
  const end = answer.indexOf("\r\n\r\n"), head = answer.slice(0, end).split("\r\n");
  for (const line of head) if (/^set-cookie:/i.test(line)) cookie = line.slice(11).split(";")[0].trim();
  return new Response(answer.slice(end + 4), { status: Number(head[0].split(" ")[1]), headers: { "Content-Type": "application/json" } });
}

async function open() {
  const [html, css, js] = await Promise.all(["/", "/style.css", "/app.js"].map(async (path) => (await request(path)).text()));
  const outside = window.fetch;
  window.fetch = (path, options) => typeof path === "string" && path.startsWith("/api/") ? request(path, options) : outside(path, options);
  const page = new DOMParser().parseFromString(html, "text/html"), style = document.createElement("style"), script = document.createElement("script");
  page.querySelectorAll("script").forEach((s) => s.remove());
  style.textContent = css + "\n#here{margin:0;padding:8px 24px;font-size:15px;background:#12372d;color:#fff}#here a{color:#bfeadb}";
  script.textContent = js;
  const here = document.createElement("p");
  here.id = "here";
  here.append("The whole program, running in this page. Nothing you type is sent. ");
  for (const [text, to] of [["How the leak works", "../"], ["Source code", "https://github.com/CristianCCW/VaultSearch"]]) {
    const a = document.createElement("a");
    a.textContent = text;
    a.href = to;
    here.append(" · ", a);
  }
  $("start-style").replaceWith(style);
  document.body.replaceChildren(here, ...page.body.children, script);
  while (!document.querySelector("#demo-list li")) await new Promise((r) => setTimeout(r, 20));
  $("compare-open").click();  // the shortest way to see what this is about
}

$("load").addEventListener("click", load);
