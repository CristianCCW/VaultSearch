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
  if (personal && (res.status === 401 || res.status === 423)) {
    if (!path.startsWith("/api/personal/")) showSetup({ state: "locked" }, "Locked because it was not used for a while. Unlock it to go on.");
  } else if (res.status === 401 && path !== "/api/login") {
    showLogin("Your session ended. Sign in again.");
  }
  if (!res.ok) throw Object.assign(new Error(data.error || "Something went wrong."), { status: res.status });
  return data;
}

function only(id) {
  for (const m of ["login", "setup", "search", "audit", "compare"]) $(m).hidden = m !== id;
  $("bar").hidden = ["login", "setup", "compare"].includes(id);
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
  document.querySelectorAll(".answer").forEach((a) => a.replaceChildren());
  for (const id of ["doc-title", "doc-meta", "doc-summary", "doc-text", "audit-status", "who-name"]) $(id).textContent = "";
  if ($("doc").open) $("doc").close();
}

function showLogin(message = "") {
  clearResults();  // nothing the last person saw stays on the page
  only("login");
  $("password").value = "";
  $("login-error").textContent = message;
  if ($("demo").hidden) $("user").focus();  // the demo offers people above the form
}

// Personal mode: choose a passphrase for a new library, or unlock an existing one.
function showSetup({ state, folder = "", user = null }, message = "") {
  clearResults();
  only("setup");
  const fresh = state === "new";
  $("setup-form").hidden = fresh && !user;
  $("setup-new").hidden = !fresh;
  $("repeat").required = $("understood").required = fresh;
  $("passphrase").autocomplete = fresh ? "new-password" : "current-password";
  $("passphrase").value = $("repeat").value = "";
  $("understood").checked = false;
  $("setup-title").textContent = fresh ? "Protect your new library" : "Unlock your library";
  $("setup-lede").textContent = fresh && !user ? "This page can no longer set up the library. Quit, then start VaultSearch again."
    : fresh ? `Choose a passphrase for “${folder}”. It encrypts the searchable copy that VaultSearch keeps on this computer. Your original files stay as they are. Use at least 15 characters. Four or five random words work well.`
    : `Enter the passphrase you chose${folder ? ` for “${folder}”` : ""}. There is no recovery. If you lost it, start over with a new library. Your original files are not affected.`;
  $("setup-go").textContent = fresh ? "Create library" : "Unlock";
  $("setup-error").textContent = message;
  if (!$("setup-form").hidden) $("passphrase").focus();
}

function showStopped() {
  clearResults();
  only("setup");
  $("setup-form").hidden = $("setup-quit").hidden = true;
  $("setup-title").textContent = "VaultSearch has stopped";
  $("setup-lede").textContent = "Your library is locked. You can close this tab.";
  $("setup-title").focus();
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
    $("logout").textContent = "Lock";
    $("quit").hidden = false;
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
    const { results, weak, related, state, reason, answer, others, filtered = 0 } = await call("/api/search", { query, mode, limit });
    if (mine !== latest) return;
    shown = limit;
    asked = query;
    $("more").hidden = results.length + filtered < limit || limit >= MOST;
    $("results").replaceChildren(...results.map(row));
    if (before) $("results").children[before]?.querySelector("button").focus();
    $("status").textContent = results.length
      ? weak ? "No strong match. These are the closest documents you can read." : "Closest matches among the documents you can read"
      : "Nothing you can read matches. Try other words.";
    if (personal) {
      $("status").dataset.state = others ? "related" : state;
      const said = (words, id) => [el("strong", words.replace(/\s+/g, " ").trim()), " in " + (id.includes("/") ? id : titleOf(id))];
      $("status").replaceChildren(...!results.length ? [el("strong", "No good match."), " Try a phrase from your files."]
        : state === "none" ? [el("strong", "No good match."), " These are only the closest files."]
        : state === "related" ? [el("strong", "Related, but may not answer this."), " " + reason]
        : others ? ["Versions of this file differ: ", ...said(answer, results[0].id), ...others.flatMap(o => [", ", ...said(o.answer, o.id)]), ". Check which one is in force."]
        : answer ? ["Likely answer: ", el("strong", answer.replace(/\s+/g, " ").trim()), " · Check the passage before relying on it."]
        : [el("strong", "Strong match."), " Check the passage before relying on it."]);
    }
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
const localDate = stamp => new Date(stamp).toLocaleDateString(undefined,{dateStyle:"medium"});
const localTime = stamp => new Date(stamp).toLocaleString(undefined,{dateStyle:"medium",timeStyle:"short"});
// Display-only removal after slicing. Byte offsets and stored source stay intact.
function displayText(id, text) {
  return /\.(md|markdown)$/i.test(id) ? text.replace(/^ {0,3}#{1,6}[ \t]+/gm,"") : text;
}

// A form feed ends each page of a PDF, each slide and each sheet.
function pageNames(id, text) {
  const kind = /\.ppt[xm]$/i.test(id) ? "Slide " : /\.xls[xm]$/i.test(id) ? "Sheet " : "Page ";
  return text.split("\f").map((_, i) => kind + (i + 1));
}
const kindName = (id) => ({ pdf: "PDF", doc: "Word", ppt: "PowerPoint", xls: "Excel" })[id.split(".").pop().toLowerCase().slice(0, 3)] ?? "Indexed copy";
function withPages(text, names, page = 1, isEnd = true) {
  const parts = text.split("\f"), out = [];
  if (parts.length === 1) return [text];
  parts.forEach((part, i) => {
    if (i && !(isEnd && i === parts.length - 1 && !part.trim())) out.push(el("span", names[page + i - 1], "page-mark"));
    out.push(i ? part.replace(/^\n/, "") : part);
  });
  return out;
}

const percent = (x) => Math.round(Math.min(1, x) * 100) + "%";

const sourceOf = (doc) => doc.source === "file import" ? doc.id : doc.source;  // the id of an imported file is its path

// The lines of a snippet as running text. A dot separates headings and rows of a table from what follows.
function runningText(parts) {
  const all = parts.map((p) => p.text).join("");
  let at = 0;
  return parts.map((p) => {
    const start = at;
    at += p.text.length;
    return { ...p, text: p.text.replace(/\s*\n\s*/g, (gap, i) => {
      const line = all.slice(all.lastIndexOf("\n", start + i - 1) + 1, start + i).trim();
      const ends = /[.,;:!?…-]$/.test(line) || !line, next = all.slice(start + i + gap.length);
      return !ends && (/\n\s*\n/.test(gap) || line.length < 60) && /^[^a-z]/.test(next) ? " · " : " ";
    }) };
  });
}

function row(hit) {
  const li = el("li"), h = el("h2"), open = el("button", hit.title), meta = el("div", undefined, "meta");
  open.type = "button";
  open.addEventListener("click", () => view(hit));
  h.append(open);
  meta.append(el("span", hit.classification, "level " + hit.classification), el("span", sourceOf(hit)));
  if (personal) {
    h.textContent = titleOf(hit.id);
    open.textContent = "Verify original";
    open.className = "quiet verify-result";
    open.setAttribute("aria-label","Verify original for " + hit.id);
    meta.replaceChildren(el("span",folderOf(hit.id)),el("span",kindName(hit.id) + (hit.place ? " · " + hit.place : /\.pdf$/i.test(hit.id) ? " · Refresh the library for page numbers" : "")));
    if (hit.modified) meta.append(el("span","File dated " + localDate(hit.modified)));
  }
  const why = [];
  if (hit.semantic > 0) why.push(`meaning ${percent(hit.semantic)}`);
  if (hit.coverage > 0) why.push(`keywords ${percent(hit.coverage)}`);
  if (!personal && hit.place) meta.append(el("span", hit.place));
  if (!personal) meta.append(el("span", why.join(", ")));
  const p = el("p", undefined, "snippet");
  const parts = personal ? hit.snippet.map((part) => ({ ...part, text: displayText(hit.id, part.text) })) : hit.snippet;
  for (const { text, mark, answer } of runningText(parts)) p.append(mark ? el("mark", text, answer ? "answer" : undefined) : text);
  if (personal) li.append(open);
  li.append(h, meta);
  if (hit.summary) li.append(el("p", "In plain words: " + hit.summary, "summary"));
  li.append(p);
  if (personal && hit.missing) li.append(el("p", hit.missing, "missing"));
  if (personal && hit.versions?.length) {
    const box = el("div", undefined, "versions");
    box.append(el("strong", "Similar files in this library"));
    for (const v of hit.versions) {
      const b = el("button", v.id);
      b.type = "button";
      b.addEventListener("click", () => view({ id: v.id, passage: [0, 0] }));
      const line = el("div");
      line.append(b, el("span", (v.modified ? " · dated " + localDate(v.modified) : "") + (v.identical ? " · same text" : " · text differs")));
      box.append(line);
    }
    box.append(el("small", "VaultSearch cannot tell which one is in force."));
    li.append(box);
  }
  return li;
}

async function view({ id, passage, place, answer }) {
  const mine = latest;
  try {
    const d = await call("/api/document", { id });
    if (mine !== latest) return;
    $("doc-title").textContent = d.title;
    $("doc-meta").replaceChildren(el("span", d.classification, "level " + d.classification), `  ${sourceOf(d)}` + (sourceOf(d) === d.id ? "" : `  ${d.id}`));
    $("doc-summary").textContent = d.summary ? "In plain words: " + d.summary : "";
    // The passage is given in bytes of UTF-8, JavaScript counts differently.
    const bytes = new TextEncoder().encode(d.text), part = (a, b) => new TextDecoder().decode(bytes.subarray(a, b));
    const shownPart = (a,b) => personal ? displayText(id,part(a,b)) : part(a,b);
    const match = el("span", undefined, "match"), whole = passage[1] - passage[0] >= bytes.length;
    const page = (at) => part(0, at).split("\f").length;
    const names = pageNames(id, d.text), cut = (a, b, isEnd) => withPages(shownPart(a, b), names, page(a), isEnd);
    const inside = (a, b, isEnd) => !answer ? cut(a, b, isEnd)
      : [...cut(a, answer[0], false), el("mark", shownPart(...answer).replaceAll("\f", " "), "answer"), ...cut(answer[1], b, isEnd)];
    match.append(...inside(...passage, false));
    $("doc-text").replaceChildren(...(d.text.includes("\f") ? [el("span", names[0], "page-mark")] : []),
      ...(whole ? inside(0, bytes.length, true) : [...cut(0, passage[0], false), match, ...cut(passage[1], bytes.length, true)]));
    if (personal) {
      selected = id;
      $("doc-title").textContent = titleOf(id);
      $("doc-meta").textContent = folderOf(id) + " · " + id.split("/").pop() + (place ? " · " + place : "");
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
$("logout").addEventListener("click", async () => {
  if (!personal) return;
  try { await call("/api/personal/lock", {}); showSetup({ state: "locked" }); }
  catch (e) { $("status").textContent = e.message; }
});
async function quit() {
  try { await call("/api/personal/quit", {}); }
  catch (e) { if (e.status) { $("status").textContent = $("setup-error").textContent = e.message; return; } }
  showStopped();
}
$("quit").addEventListener("click", quit);
$("setup-quit").addEventListener("click", quit);
$("setup-form").addEventListener("submit", async (e) => {
  e.preventDefault();
  const passphrase = $("passphrase").value, fresh = !$("setup-new").hidden;
  $("setup-error").textContent = "";
  if (fresh && passphrase !== $("repeat").value) { $("setup-error").textContent = "The two passphrases differ."; return; }
  $("setup-go").disabled = true;
  try {
    const me = await call("/api/personal/unlock", { passphrase });
    $("passphrase").value = $("repeat").value = "";
    showSearch(me);
  } catch (err) {
    $("setup-error").textContent = err.message;
    if (!fresh) $("passphrase").select();
  } finally { $("setup-go").disabled = false; }
});
$("logout").addEventListener("click", async () => { if (personal) return; try { await call("/api/logout", {}); } catch { /* signed out here anyway */ } showLogin(); });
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
  $("difference").hidden = $("reindex").hidden = true;
  $("open-original").disabled = $("reveal").disabled = true;
  $("check-source").disabled = true;
  try {
    const result = await call("/api/library", {action:"verify",id});
    if (id !== selected) return;
    const same = result.state === "matched";
    const notice = same ? "Same as the file on disk" : "Source " + result.state + ". Do not rely on this indexed copy.";
    $("difference").hidden = same;
    $("open-original").hidden = $("reveal").hidden = !same;  // the program opens only what it has just checked
    $("reindex").hidden = same || result.state === "missing";
    $("source-state").className = same ? "verified" : "error";
    $("source-state").textContent = notice + " · Checked " + localTime(result.checked) + (same ? "" : " · Indexed " + localTime(result.indexed));
    $("open-original").disabled = $("reveal").disabled = !same;
    const original = displayText(id,result.original ?? "No readable original available.");
    const names = pageNames(id, original);
    $("original").replaceChildren(...(original.includes("\f") ? [el("span", names[0], "page-mark")] : []), ...withPages(original, names));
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
    const order = data.preview ? ["changed","read again","new","missing","skipped","unchanged"] :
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
    $("source-state").textContent = "Windows could not open this item. Check the file again and look at its default app.";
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

// Demo: one question for two people, and what a usual design would have shown them.
const COMPARE = [
  "What do engineers earn here?",
  "Is anyone going to be laid off?",
  "Are we buying another company?",
  "Which hotel price is allowed on a business trip?",
];
const sides = [...document.querySelectorAll(".side")];
const plural = (n, one, many = one + "s") => `${n.toLocaleString("en")} ${n === 1 ? one : many}`;

function offerCompare({ users, password }) {
  sides.forEach((side, i) => {
    const pick = el("select");
    pick.setAttribute("aria-label", i ? "Second person" : "First person");
    pick.append(...users.map((u) => Object.assign(el("option", `${u.display}, ${u.title.toLowerCase()}`), { value: u.name })));
    pick.value = i ? "victoria.reyes" : "sam.okafor";
    pick.addEventListener("change", () => compare());
    side.append(pick, el("div", undefined, "answer"));
  });
  $("compare-examples").append(...COMPARE.map((q) => {
    const b = el("button", q, "quiet");
    b.type = "button";
    b.addEventListener("click", () => { $("compare-query").value = q; compare(); });
    return b;
  }));
  $("compare-open").addEventListener("click", () => {
    only("compare");
    $("compare-title").focus();
    if (!$("compare-query").value) $("compare-query").value = COMPARE[0];
    compare();
  });
  $("compare-close").addEventListener("click", () => showLogin());
  $("compare-form").addEventListener("submit", (e) => { e.preventDefault(); compare(); });

  async function compare() {
    const query = $("compare-query").value.trim();
    if (!query) return;
    const mine = ++latest;
    $("compare-status").textContent = "Searching…";
    try {
      const [left, right] = sides.map((s) => s.querySelector("select").value);
      const { documents, people } = await call("/api/demo/compare", { query, left, right });
      if (mine !== latest) return;
      people.forEach((p, i) => answer(sides[i], p, documents, query, false));
      $("compare-status").textContent = "";
    } catch (e) {
      if (mine === latest) $("compare-status").textContent = e.message;
    }
  }

  function answer(side, person, documents, query, usual) {
    const { results, filtered } = person, name = users.find((u) => u.name === person.user).display.split(" ")[0];
    const rank = new Map(results.map((h, i) => [h.id, i])), hidden = documents - person.readable;
    const moved = filtered.filter((h, i) => rank.get(h.id) !== i).length;
    const scores = filtered.filter((h) => rank.has(h.id) && results[rank.get(h.id)].score !== h.score).length;
    const box = el("div", undefined, "answer");
    const facts = el("p", undefined, "meta");
    facts.append(el("span", person.clearance, "level " + person.clearance), `may open ${person.readable.toLocaleString("en")} of ${plural(documents, "document")}`);
    const list = el("ol");
    (usual ? filtered : results).forEach((h, i) => {
      const li = el("li"), at = rank.get(h.id);
      li.append(el("span", h.title, "name"), " ", el("span", h.classification, "level " + h.classification));
      if (usual && at !== i) li.append(el("span", at === undefined ? "VaultSearch: not among the first 10" : `VaultSearch: number ${at + 1}`, "moved"));
      list.append(li);
    });
    const verdict = usual ? `One index for everybody, forbidden results removed. This is what ${name} would see.`
      : person.weak ? `Nothing ${name} may open answers this. The closest:` : `What ${name} sees:`;
    box.append(facts, el("p", verdict, usual ? "verdict usual" : "verdict"), list);
    const note = el("div", undefined, "leak");
    note.append(el("p", !hidden ? `Nothing is hidden from ${name}.`
      : moved ? `In a usual search, the ${plural(hidden, "document")} hidden from ${name} would change ${plural(moved, "place")} in this list.`
      : scores ? `In a usual search the order would be the same this time, but the documents hidden from ${name} would change ${plural(scores, "score")}.`
      : "In a usual search this list would be the same."));
    if (moved) {
      const flip = el("button", usual ? "Back to VaultSearch" : "Show that list", "quiet");
      flip.type = "button";
      flip.addEventListener("click", () => { answer(side, person, documents, query, !usual); side.querySelector(".leak button").focus(); });
      note.append(flip);
    }
    const enter = el("button", `Sign in as ${name}`, "quiet");
    enter.type = "button";
    enter.addEventListener("click", async () => { await login(person.user, password); if (!$("search").hidden) { $("query").value = query; search(); } });
    note.append(enter);
    box.append(note);
    side.querySelector(".answer").replaceWith(box);
  }
}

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
      offerCompare(demo);
      $("login").insertBefore($("demo"), $("login-form"));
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
    if (personal) document.title = "VaultSearch · Personal library";
    if (personal && (me.state !== "open" || !me.user)) showSetup(me);
    else me.user ? showSearch(me) : showLogin();
  } catch (e) {
    if (personal) showSetup({ state: "locked" }, e.message);
    else showLogin(e.message);
  }
})();
