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
const PAGE = 10, MOST = 50;
let personal = false, selected = null;
let shown = PAGE, asked = "";  // what the results on the page answer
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
  selected = null;
  $("library").hidden = true;
  $("library-toggle").textContent = "";
  for (const id of ["original","source-state","folder","files","issues","library-status","file-count"]) $(id).replaceChildren();
  $("results").replaceChildren();
  $("more").hidden = true;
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
  if (personal) {
    $("login-form").hidden = true;
    document.querySelector("#login .lede").textContent = message || "Session closed. Restart the personal launcher to unlock.";
  } else $("user").focus();
}

function showSearch(me) {
  clearResults();
  $("who-name").textContent = me.user;
  $("who-level").textContent = me.clearance;
  $("who-level").className = "level " + me.clearance;
  $("audit-open").hidden = !me.auditor;
  $("suggestions").hidden = false;
  only("search");
  if (personal) {
    $("suggestions").hidden = true;
    $("search-form").hidden = true;
    $("library").hidden = false;
    $("who-name").textContent = "Personal library";
    $("who-level").hidden = true;
    $("query").placeholder = "Search the indexed text";
    libraryAction("list");
  }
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

async function search(limit = PAGE, query = $("query").value.trim()) {
  if (personal && !$("library-toggle").hidden && $("apply").hidden) expandLibrary(false);
  const before = limit > PAGE ? $("results").children.length : 0;  // "Show more" keeps what is there
  if (!query) return;
  const mode = document.querySelector("input[name=mode]:checked").value;
  const mine = ++latest;
  $("suggestions").hidden = true;
  if (!before) $("more").hidden = true;
  $("status").textContent = "Searching…";
  $("related").textContent = "";
  try {
    const { results, weak, related, filtered = 0 } = await call("/api/search", { query, mode, limit });
    if (mine !== latest) return;
    shown = limit;
    asked = query;
    $("more").hidden = results.length + filtered < limit || limit >= MOST;
    $("results").replaceChildren(...results.map(row));
    if (before) $("results").children[before]?.querySelector("button").focus();
    $("status").textContent = results.length
      ? weak ? "No strong match. These are the closest documents you can read." : "Closest matches among the documents you can read"
      : "Nothing you can read matches. Try other words.";
    if (personal) $("status").textContent = !results.length ? "No matches. Try a phrase from your files." :
      weak ? "Weak matches · check the source before relying on these results." : "Matching documents · verify the passage before relying on it.";
    $("related").textContent = related ? "Also looked for: " + related.replaceAll("; ", ", ") : "";
  } catch (e) {
    if (mine === latest) { $("results").replaceChildren(); $("status").textContent = e.message; }
  }
}

function expandLibrary(open) {
  $("library-body").hidden = !open;
  $("library-toggle").setAttribute("aria-expanded", String(open));
}
$("library-toggle").onclick = () => expandLibrary($("library-body").hidden);
const titleOf = id => id.split("/").pop().replace(/\.[^.]+$/, "").replace(/_/g," ");
const folderOf = id => [$("folder").textContent, ...id.split("/").slice(0,-1)].join(" / ");
const localTime = stamp => new Date(stamp).toLocaleString(undefined,{dateStyle:"medium",timeStyle:"short"});
// Display-only removal after slicing. Byte offsets and stored source stay intact.
function displayText(id, text) {
  return /\.(md|markdown)$/i.test(id) ? text.replace(/^ {0,3}#{1,6}[ \t]+/gm,"") : text;
}

const percent = (x) => Math.round(Math.min(1, x) * 100) + "%";

function row(hit) {
  const li = el("li"), h = el("h2"), open = el("button", hit.title), meta = el("div", undefined, "meta");
  open.type = "button";
  open.addEventListener("click", () => view(hit));
  h.append(open);
  meta.append(el("span", hit.classification, "level " + hit.classification), el("span", hit.source));
  if (personal) {
    h.textContent = titleOf(hit.id);
    open.textContent = "Verify original";
    open.className = "quiet verify-result";
    open.setAttribute("aria-label","Verify original for " + hit.id);
    meta.replaceChildren(el("span",folderOf(hit.id)),el("span",/\.pdf$/i.test(hit.id) ? "Indexed PDF · Page unavailable" : "Indexed copy"));
  }
  const why = [];
  if (hit.semantic > 0) why.push(`meaning ${percent(hit.semantic)}`);
  if (hit.coverage > 0) why.push(`keywords ${percent(hit.coverage)}`);
  if (!personal) meta.append(el("span", why.join(", ")));
  const p = el("p", undefined, "snippet");
  for (const part of hit.snippet) {
    const text = personal ? displayText(hit.id,part.text) : part.text;
    p.append(part.mark ? el("mark", text) : text);
  }
  if (personal) li.append(open);
  li.append(h, meta);
  if (hit.summary) li.append(el("p", "In plain words: " + hit.summary, "summary"));
  li.append(p);
  return li;
}

async function view({ id, passage }) {
  const mine = latest;
  try {
    const d = await call("/api/document", { id });
    if (mine !== latest) return;
    $("doc-title").textContent = d.title;
    $("doc-meta").replaceChildren(el("span", d.classification, "level " + d.classification), `  ${d.source}  ${d.id}`);
    $("doc-summary").textContent = d.summary ? "In plain words: " + d.summary : "";
    // The passage is given in bytes of UTF-8, JavaScript counts differently.
    const bytes = new TextEncoder().encode(d.text), part = (a, b) => new TextDecoder().decode(bytes.subarray(a, b));
    const shownPart = (a,b) => personal ? displayText(id,part(a,b)) : part(a,b);
    const match = el("span", shownPart(...passage), "match"), whole = passage[1] - passage[0] >= bytes.length;
    $("doc-text").replaceChildren(...(whole ? [shownPart(0)] : [shownPart(0, passage[0]), match, shownPart(passage[1])]));
    if (personal) {
      selected = id;
      $("doc-title").textContent = titleOf(id);
      $("doc-meta").textContent = folderOf(id) + " · " + id.split("/").pop();
      $("verification").hidden = false;
      checkSource();
    }
    $("doc").showModal();
    $("doc-text").scrollTop = whole ? 0 : Math.max(0, match.offsetTop - $("doc-text").offsetTop - 40);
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
    $("audit-title").focus();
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
$("more").addEventListener("click", () => search(Math.min(MOST, shown + 2 * PAGE), asked));
document.querySelectorAll("input[name=mode]").forEach((r) => r.addEventListener("change", () => search()));
$("logout").addEventListener("click", async () => { try { await call("/api/logout", {}); } catch { /* signed out here anyway */ } showLogin(); });
$("audit-open").addEventListener("click", audit);
$("audit-close").addEventListener("click", () => { only("search"); $("audit-open").focus(); });
$("doc-close").addEventListener("click", () => $("doc").close());

$("doc").addEventListener("click", (e) => { if (e.target === $("doc")) $("doc").close(); });  // click outside
document.addEventListener("keydown", (e) => {  // "/" jumps to the search box
  if (e.key !== "/" || $("search").hidden || $("doc").open || /^(INPUT|TEXTAREA)$/.test(document.activeElement.tagName)) return;
  e.preventDefault();
  $("query").select();
});

async function checkSource() {
  const id = selected;
  $("original").textContent = "";
  $("source-state").textContent = "Reading original…";
  $("open-original").disabled = $("reveal").disabled = true;
  $("check-source").disabled = true;
  try {
    const result = await call("/api/library", {action:"verify",id});
    if (id !== selected) return;
    const same = result.state === "matched";
    const notice = same ? "Matched when checked" : "Source " + result.state + ". Do not rely on this indexed copy.";
    $("source-state").className = same ? "verified" : "error";
    $("source-state").textContent = notice + " · " + localTime(result.checked) + " · Indexed " + localTime(result.indexed);
    if (result.page === null) $("source-state").textContent += " · Page unavailable";
    $("open-original").disabled = $("reveal").disabled = !same;
    $("original").textContent = displayText(id,result.original ?? "No readable original available.");
  } catch (e) {
    if (selected === id) $("source-state").textContent = "Could not verify this file. " + e.message;
  } finally { $("check-source").disabled = false; }
}

async function libraryAction(action, id = "") {
  if (action === "remove" && !confirm("Remove this indexed copy? The original and backups remain. Importing the folder can add it again.")) return;
  if ($("doc").open) $("doc").close();
  const mine = ++latest;
  $("results").replaceChildren();
  $("more").hidden = true;
  $("status").textContent = $("related").textContent = "";
  const batch = ["import","preview","apply"].includes(action);
  expandLibrary(true);
  $("library-toggle").disabled = true;
  const status = $("library-status");
  status.className = "";
  status.textContent = batch ? "Scanning subfolders…" : "Reading library…";
  $("issues").replaceChildren();
  $("apply").hidden = $("dismiss").hidden = $("report").hidden = true;
  $("cancel").hidden = $("progress").hidden = !batch;
  $("progress").removeAttribute("value");
  $("cancel").disabled = false;
  $("inventory").open = false;
  $("files").inert = $("refresh").disabled = $("import-files").disabled = $("search-form").inert = true;
  let finished = false;
  async function poll() {
    try {
      const p = await call("/api/library",{action:"progress"});
      if (finished || mine !== latest) return;
      if (p.phase !== "Idle") {
        status.textContent = p.cancel ? "Cancelling after this file…" :
          p.phase + " · " + p.done + (p.total ? " of " + p.total : "") + " files";
        $("cancel").disabled = p.cancel || p.phase === "Saving";
        if (p.total) {
          $("progress").max = p.total;
          $("progress").value = p.done;
        }
      }
    } catch { /* The main response reports connection errors. */ }
    if (!finished) timer = setTimeout(poll,180);
  }
  let timer = batch && setTimeout(poll,100);
  try {
    const data = await call("/api/library",{action,id});
    finished = true;
    if (mine !== latest) return;
    if (data.stopped) throw Error(data.stopped);
    $("folder").textContent = data.folder;
    $("welcome").hidden = $("import-files").hidden = !!data.items.length || !!data.preview;
    $("refresh").hidden = !!data.preview || !data.items.length;
    $("apply").hidden = $("dismiss").hidden = !data.preview;
    $("apply").onclick = () => libraryAction("apply",data.preview);
    const counts = {};
    const label = f => data.preview ? (f.change === "new" && f.reason ? "skipped" : f.change) : f.state;
    const order = data.preview ? ["changed","new","missing","skipped","unchanged"] :
      ["failed","no extractable text","too large","unsupported","indexed"];
    data.report.sort((a,b) => order.indexOf(label(a)) - order.indexOf(label(b)));
    for (const f of data.report) {
      const key = label(f);
      counts[key] = (counts[key] || 0) + 1;
      const li = el("li",f.id);
      li.prepend(el("strong",(data.preview && key !== "skipped" ? key + " · " : "") + f.state));
      if (f.reason) li.className = "attention";
      if (f.reason) li.append(el("span",f.reason));
      $("issues").append(li);
    }
    $("issues").scrollTop = 0;
    $("report").hidden = !data.report.length;
    $("report").open = !!data.preview || data.report.some(f=>f.reason);
    $("report-title").textContent = data.preview ? "Preview · missing copies stay indexed" : "File report";
    status.textContent = action === "remove" ? "Removed from index. Original unchanged." :
      (data.preview ? "Review before applying · " : "") + (Object.entries(counts).map(([key,n]) => n+" "+key).join(" · ") ||
      (action === "list" ? "Ready for manual " + (data.items.length ? "refresh." : "import.") : "No files found. Add a document and try again."));
    $("inventory").hidden = !data.items.length;
    $("file-count").textContent = data.items.length + " indexed · check or remove files";
    $("files").replaceChildren();
    for (const item of data.items) {
      const button = el("button","Verify original");
      button.dataset.path = item.relative;
      button.setAttribute("aria-label","Verify original for " + item.relative);
      button.className = "quiet";
      button.onclick = () => view({id:item.relative,passage:[0,0]});
      const entry = el("div",undefined,"file-entry");
      const label = el("div",titleOf(item.relative));
      label.append(el("small",folderOf(item.relative) + " · " + item.relative.split(".").pop().toUpperCase()));
      entry.append(label,button);
      $("files").append(entry);
    }
    const issues = data.report.filter(f=>f.reason).length;
    $("library-toggle").textContent = data.folder + " · " + data.items.length + " indexed" +
      (issues ? " · " + issues + " to review" : "") + " · Manage library";
    $("library-toggle").hidden = !data.items.length;
    $("search-form").hidden = !data.items.length;
    expandLibrary(!data.items.length || !!data.preview || action === "reindex" && !!issues);
    if (data.items.length && !data.preview) requestAnimationFrame(()=>$("query").focus());
    if (action === "list" && !data.items.length) status.textContent = "Ready for manual import. Your original files stay in place.";
    if (data.items.length && $("query").value.trim()) await search();
  } catch (e) {
    if (mine !== latest) return;
    status.className = "error";
    status.textContent = e.message;
    $("refresh").hidden = false;
  } finally {
    finished = true;
    clearTimeout(timer);
    $("cancel").hidden = $("progress").hidden = true;
    $("library-toggle").disabled = false;
    $("files").inert = $("refresh").disabled = $("import-files").disabled = $("search-form").inert = false;
  }
}
$("cancel").onclick = async () => {
  try { await call("/api/library",{action:"cancel"}); }
  catch (e) { $("library-status").textContent = "Cancellation unconfirmed. " + e.message; }
};
$("refresh").onclick = () => libraryAction("preview");
$("dismiss").onclick = () => libraryAction("list");
$("import-files").onclick = () => libraryAction("import");
async function external(action) {
  if (action === "open" && !confirm("Open this trusted file in its default Windows app? That app may run active content, connect online or save history.")) return;
  try { await call("/api/library",{action,id:selected}); }
  catch {
    $("source-state").className = "error";
    $("source-state").textContent = "Windows could not open this item. Check the original again and check the default app.";
  }
}
$("open-original").onclick = () => external("open");
$("reveal").onclick = () => external("reveal");
$("check-source").onclick = checkSource;
$("reindex").onclick = () => libraryAction("reindex", selected);
$("remove").onclick = () => libraryAction("remove", selected);
$("doc").addEventListener("close", () => {
  selected = null;
  $("original").textContent = $("doc-text").textContent = "";
});

const offerExamples = () => $("suggestions").append(el("p", "For example:"), ...EXAMPLES.map((q) => {
  const b = el("button", q);
  b.type = "button";
  b.addEventListener("click", () => { $("query").value = q; search(); });
  return b;
}));

(async () => {
  try {
    const code = new URLSearchParams(location.hash.slice(1)).get("personal");
    if (code) history.replaceState(null, "", location.pathname);
    const demo = await call("/api/demo");
    personal = !!demo.personal;
    if (personal && code) await call("/api/personal/start", {code});
    $("demo").hidden = !demo.enabled;
    if (demo.enabled) {  // they fit the demo documents only
      offerExamples();
      $("query").placeholder = "Ask a question or type an identifier such as AC-2(1)";
    }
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
