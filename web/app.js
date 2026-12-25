"use strict";
const $ = (id) => document.getElementById(id);
const el = (tag, text, cls) => {  // text only ever goes in as text, never as markup
  const e = document.createElement(tag);
  if (text !== undefined) e.textContent = text;
  if (cls) e.className = cls;
  return e;
};
const EXAMPLES = [
  "How do we stop former employees from getting into our systems?",
  "Are we buying another company?",
  "How much does a senior developer earn?",
  "Hackers encrypted our files and asked for cryptocurrency",
  "AC-2(1)",
];
let latest = 0;  // drops answers that arrive after a newer question or a sign-out

async function call(path, body) {
  const opt = body === undefined ? {} : {
    method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body),
  };
  let res, data;
  try {
    res = await fetch(path, { ...opt, credentials: "same-origin" });
    data = await res.json();
  } catch {
    throw new Error("Cannot reach VaultSearch. Is it still running?");
  }
  if (res.status === 401 && path !== "/api/login") {
    showLogin("Your session ended. Sign in again.");
  }
  if (!res.ok) throw Object.assign(new Error(data.error || "Something went wrong."), { status: res.status });
  return data;
}

function only(id) {
  for (const m of ["login", "search", "audit"]) $(m).hidden = m !== id;
  $("bar").hidden = id === "login";
}

function clearResults() {
  latest++;
  $("results").replaceChildren();
  $("status").textContent = "";
  $("related").textContent = "";
  $("query").value = "";
  $("audit-rows").replaceChildren();
  for (const id of ["doc-title", "doc-meta", "doc-summary", "doc-text", "audit-status", "who-name"]) $(id).textContent = "";
  if ($("doc").open) $("doc").close();
}

function showLogin(message = "") {
  clearResults();  // nothing the last person saw stays on the page
  only("login");
  $("password").value = "";
  $("login-error").textContent = message;
  $("user").focus();
}

function showSearch(me) {
  clearResults();
  $("who-name").textContent = me.user;
  $("who-level").textContent = me.clearance;
  $("who-level").className = "level " + me.clearance;
  $("audit-open").hidden = !me.auditor;
  $("suggestions").hidden = false;
  only("search");
  $("query").focus();
}

async function login(user, password) {
  $("login-error").textContent = "";
  try {
    showSearch(await call("/api/login", { user, password }));
  } catch (e) {
    $("login-error").textContent = e.message;
    $("password").value = "";
  }
}

async function search() {
  const query = $("query").value.trim();
  if (!query) return;
  const mode = document.querySelector("input[name=mode]:checked").value;
  const mine = ++latest;
  $("suggestions").hidden = true;
  $("status").textContent = "Searching…";
  $("related").textContent = "";
  try {
    const { results, weak, related } = await call("/api/search", { query, mode });
    if (mine !== latest) return;
    $("results").replaceChildren(...results.map(row));
    $("status").textContent = results.length
      ? weak ? "No strong match. These are the closest documents you can read." : "Closest matches among the documents you can read"
      : "Nothing you can read matches. Try other words.";
    $("related").textContent = related ? "Also looked for: " + related.replaceAll("; ", ", ") : "";
  } catch (e) {
    if (mine === latest) { $("results").replaceChildren(); $("status").textContent = e.message; }
  }
}

const percent = (x) => Math.round(Math.min(1, x) * 100) + "%";

function row(hit) {
  const li = el("li"), h = el("h2"), open = el("button", hit.title), meta = el("div", undefined, "meta");
  open.type = "button";
  open.addEventListener("click", () => view(hit.id));
  h.append(open);
  meta.append(el("span", hit.classification, "level " + hit.classification), el("span", hit.source));
  const why = [];
  if (hit.semantic > 0) why.push(`meaning ${percent(hit.semantic)}`);
  if (hit.coverage > 0) why.push(`keywords ${percent(hit.coverage)}`);
  meta.append(el("span", why.join(", ")));
  const p = el("p", undefined, "snippet");
  for (const part of hit.snippet) p.append(part.mark ? el("mark", part.text) : part.text);
  li.append(h, meta);
  if (hit.summary) li.append(el("p", "In plain words: " + hit.summary, "summary"));
  li.append(p);
  return li;
}

async function view(id) {
  const mine = latest;
  try {
    const d = await call("/api/document", { id });
    if (mine !== latest) return;
    $("doc-title").textContent = d.title;
    $("doc-meta").replaceChildren(el("span", d.classification, "level " + d.classification), `  ${d.source}  ${d.id}`);
    $("doc-summary").textContent = d.summary ? "In plain words: " + d.summary : "";
    $("doc-text").textContent = d.text;
    $("doc").showModal();
    $("doc-text").scrollTop = 0;
  } catch (e) {
    $("status").textContent = e.message;
  }
}

async function audit() {
  const mine = latest;
  try {
    const { status, records } = await call("/api/audit");
    if (mine !== latest) return;
    only("audit");
    $("audit-status").textContent = status.intact
      ? `Verified: all ${status.records} records are intact. The newest ${records.length} are shown.`
      : status.problem;
    $("audit-status").className = status.intact ? "" : "error";
    $("audit-rows").replaceChildren(...records.map((r) => {
      const tr = el("tr"), d = r.detail || {};
      const detail = Object.entries(d).map(([k, v]) => `${k}: ${Array.isArray(v) ? v.join(", ") || "none" : v}`).join("; ");
      tr.append(el("td", r.time.replace("T", " ").replace("Z", "")), el("td", r.actor), el("td", r.action), el("td", detail));
      return tr;
    }));
  } catch (e) {
    $("status").textContent = e.message;
  }
}

$("login-form").addEventListener("submit", (e) => { e.preventDefault(); login($("user").value.trim(), $("password").value); });
$("search-form").addEventListener("submit", (e) => { e.preventDefault(); search(); });
document.querySelectorAll("input[name=mode]").forEach((r) => r.addEventListener("change", search));
$("logout").addEventListener("click", async () => { try { await call("/api/logout", {}); } catch { /* signed out here anyway */ } showLogin(); });
$("audit-open").addEventListener("click", audit);
$("audit-close").addEventListener("click", () => only("search"));
$("doc-close").addEventListener("click", () => $("doc").close());

$("doc").addEventListener("click", (e) => { if (e.target === $("doc")) $("doc").close(); });  // click outside
document.addEventListener("keydown", (e) => {  // "/" jumps to the search box
  if (e.key !== "/" || $("search").hidden || $("doc").open || /^(INPUT|TEXTAREA)$/.test(document.activeElement.tagName)) return;
  e.preventDefault();
  $("query").select();
});

$("suggestions").append(el("p", "For example:"), ...EXAMPLES.map((q) => {
  const b = el("button", q);
  b.type = "button";
  b.addEventListener("click", () => { $("query").value = q; search(); });
  return b;
}));

(async () => {
  try {
    const demo = await call("/api/demo");
    $("demo").hidden = !demo.enabled;
    $("demo-list").replaceChildren(...demo.users.map((u) => {
      const li = el("li"), b = el("button", u.display);
      b.type = "button";
      b.append(el("span", u.title));
      b.addEventListener("click", () => login(u.name, demo.password));
      li.append(b);
      return li;
    }));
    const me = await call("/api/me");
    me.user ? showSearch(me) : showLogin();
  } catch (e) {
    showLogin(e.message);
  }
})();
