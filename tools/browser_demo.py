"""Compiles the demo to WebAssembly, so that it runs inside a web page: vaultsearch.js, vaultsearch.wasm and files.json in docs/demo.

    python tools/browser_demo.py              needs Emscripten (used: 7.0.5); em++ on the PATH or EMSDK set
    python tools/browser_demo.py --check      only tells whether the sources have changed since

The page loads models and documents from a published version of the repository (FROM), so they need not be stored twice.
The sources, the pages in web/ and the server are the same as in the native program."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import hashlib, json, os, re, shutil, subprocess as sp, sys

FROM = "https://raw.githubusercontent.com/CristianCCW/VaultSearch/v1.2.0/"
FILES = ["models/leaf-ir.vsm", "models/leaf-mt.vsm", "models/second-look.pair", "models/glossary.txt", "models/glossary.vectors",
         "data/nist/nist.jsonl", "data/internal/internal.jsonl", "data/demo.vectors"]
root = Path(__file__).resolve().parents[1]
os.chdir(root)
cm = Path("CMakeLists.txt").read_text()
core = re.search(r"add_library\(vault_core STATIC(.*?)\)", cm, re.S)[1].replace("${ASSETS}", "build-browser/web_assets.cpp").split()
sources = sorted(p for d in ("src", "web", "third_party/json", "third_party/httplib", "third_party/monocypher") for p in Path(d).rglob("*") if p.is_file())
state = hashlib.sha256()
for p in [Path("tools/browser_demo.py"), *sources]: state.update(p.as_posix().encode() + b"\0" + p.read_bytes().replace(b"\r\n", b"\n") + b"\0")
if "--check" in sys.argv:
    fresh = json.loads(Path("docs/demo/files.json").read_text())["source"] == state.hexdigest()
    print("docs/demo is up to date" if fresh else "::warning::The sources have changed since docs/demo was compiled. Run tools/browser_demo.py")
    sys.exit()
out = Path("build-browser")
out.mkdir(exist_ok=True)
folder = Path(os.environ["EMSDK"], "upstream", "emscripten") if "EMSDK" in os.environ else None
emxx, emcc = (shutil.which(n, path=str(folder) if folder else None) or sys.exit(n + " not found; install Emscripten") for n in ("em++", "emcc"))

version = re.search(r"project\(VaultSearch VERSION ([\d.]+)", cm)[1]
assets = out / "web_assets.cpp"
pages = [("index.html", "/", "html"), ("app.js", "/app.js", "javascript"), ("style.css", "/style.css", "css")]
rows = [f'{{"{url}", "text/{mime}; charset=utf-8", k{i}, sizeof k{i} - 1}}' for i, (_, url, mime) in enumerate(pages)]
quoted = lambda data: "\n".join('"' + "".join(chr(b) if 32 <= b < 127 and b not in b'"\\?' else f"\\{b:03o}" for b in data[i:i + 120]) + '"' for i in range(0, len(data), 120))
source = '#include "web_assets.hpp"\n' + "".join(f"static const char k{i}[] =\n{quoted(Path('web', f).read_bytes().replace(bytes([13]), b''))};\n" for i, (f, _, _) in enumerate(pages)) \
    + "namespace vs { const std::vector<WebAsset>& webAssets() { static const std::vector<WebAsset> a{" + ", ".join(rows) + "}; return a; } }\n"
if not assets.exists() or assets.read_text() != source: assets.write_text(source, newline="\n")

files = ["third_party/monocypher/monocypher.c"] + core + ["src/browser.cpp"]
newest = max(p.stat().st_mtime for d in ("src", "third_party") for p in Path(d).rglob("*") if p.suffix in (".inc", ".hpp", ".h"))
newest = max(newest, Path(__file__).stat().st_mtime)
flags = ["-O3", "-DNDEBUG", "-msimd128", "-fwasm-exceptions", f'-DVS_VERSION="{version}"', f"-ffile-prefix-map={root.as_posix()}=."]


def compile_one(f):
    o = out / (Path(f).name + ".o")
    if not o.exists() or o.stat().st_mtime < max(newest, Path(f).stat().st_mtime):
        language = [emcc] if f.endswith(".c") else [emxx, "-std=c++20", "-Isrc", "-isystem", "third_party/json", "-isystem", "third_party/httplib"]
        sp.run(language + ["-isystem", "third_party/monocypher"] + flags + ["-c", f, "-o", str(o)], check=True)
    return str(o)


with ThreadPoolExecutor(6) as pool: objects = list(pool.map(compile_one, files))
sp.run([emxx, *objects, *flags, "-sALLOW_MEMORY_GROWTH", "-sINITIAL_MEMORY=268435456", "-sMAXIMUM_MEMORY=2147483648", "-sSTACK_SIZE=1048576", "-sMODULARIZE",
        "-sEXPORT_NAME=VaultSearch", "-sENVIRONMENT=worker,node", "-sEXPORTED_RUNTIME_METHODS=FS,ccall", "-sFORCE_FILESYSTEM", "-o", str(out / "vaultsearch.js")], check=True)
files = [{"path": f, "size": len(b := Path(f).read_bytes()), "sha256": hashlib.sha256(b).hexdigest()} for f in FILES]
(out / "files.json").write_text(json.dumps({"from": FROM, "source": state.hexdigest(), "list": files}, indent=1) + "\n", newline="\n")
for name in ("vaultsearch.js", "vaultsearch.wasm", "files.json"):
    made = (out / name).read_bytes()
    if name.endswith(".js"): made = made.replace(b"\r\n", b"\n")
    print(name, f"{len(made):,} bytes")
    Path("docs", "demo", name).write_bytes(made)
