// Runs the program apart from the page, so that the page stays responsive during a search.
importScripts("vaultsearch.js");
let program = null;
const run = {
  async compile() { program ??= await VaultSearch(); },
  file({ path, bytes }) {
    program.FS.mkdirTree("/" + path.split("/").slice(0, -1).join("/"));
    program.FS.writeFile("/" + path, new Uint8Array(bytes));
  },
  start() {
    const error = program.ccall("vs_start", "string", [], []);
    if (error) throw new Error(error);
    for (const name of program.FS.readdir("/models")) if (!name.startsWith(".")) program.FS.unlink("/models/" + name);  // they are in memory now
  },
  request: (text) => program.ccall("vs_answer", "string", ["string"], [text]),
};
onmessage = async ({ data: { id, what, value } }) => {
  try { postMessage({ id, answer: await run[what](value) }); }
  catch (e) { postMessage({ id, error: String(e?.message ?? e) }); }
};
