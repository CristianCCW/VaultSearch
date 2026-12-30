// Checks the demo of docs/demo in Node: node tools/check_demo.mjs
// Starts the compiled program, asks as two people, and compares with what each may see.
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";

const root = new URL("../", import.meta.url), read = (path) => readFileSync(new URL(path, root));
const start = createRequire(import.meta.url)(fileURLToPath(new URL("docs/demo/vaultsearch.js", root)));
const program = await start({ wasmBinary: read("docs/demo/vaultsearch.wasm") });
for (const f of JSON.parse(read("docs/demo/files.json")).list) {
  const bytes = read(f.path);
  assert.equal(createHash("sha256").update(bytes).digest("hex"), f.sha256, f.path + " differs from the published file that the page loads");
  program.FS.mkdirTree("/" + f.path.split("/").slice(0, -1).join("/"));
  program.FS.writeFile("/" + f.path, bytes);
}
assert.equal(program.ccall("vs_start", "string", [], []), "");

function person() {
  let cookie = "";
  return (path, body) => {
    const text = body ? JSON.stringify(body) : "";
    const head = [`${body ? "POST" : "GET"} ${path} HTTP/1.1`, "Host: localhost:8080", "Content-Type: application/json", "Content-Length: " + Buffer.byteLength(text), ...(cookie ? ["Cookie: " + cookie] : [])];
    const answer = program.ccall("vs_answer", "string", ["string"], [head.join("\r\n") + "\r\n\r\n" + text]), end = answer.indexOf("\r\n\r\n");
    cookie = /^set-cookie: ([^;]*)/im.exec(answer.slice(0, end))?.[1] ?? cookie;
    return { status: Number(answer.split(" ")[1]), body: answer.slice(end + 4), get json() { return JSON.parse(this.body); } };
  };
}
const password = "demo-password-only", secret = "MD-SEC-044";
const question = { query: "Known holes in our systems that are not patched yet", mode: "hybrid", limit: 50 };
const maya = person(), sam = person(), nobody = person();
assert.equal(maya("/api/login", { user: "maya.chen", password }).status, 200);
assert.equal(sam("/api/login", { user: "sam.okafor", password }).status, 200);
assert.equal(nobody("/api/search", question).status, 401);
assert.equal(maya("/api/search", question).json.results[0].id, secret);
assert(!sam("/api/search", question).json.results.some((r) => r.id === secret));
assert.equal(maya("/api/document", { id: secret }).status, 200);
assert.equal(sam("/api/document", { id: secret }).body, sam("/api/document", { id: "nothing" }).body);
const both = nobody("/api/demo/compare", { query: question.query, left: "sam.okafor", right: "maya.chen" });
assert.equal(both.status, 200, both.body);
assert(nobody("/").body.includes('src="/app.js"') && nobody("/app.js").body.includes("compare-open"));
console.log("PASS the demo inside a web page: two people, a hidden document, the comparison and the pages");
