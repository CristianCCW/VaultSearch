"""python tools/scale.py 1000 [--kill]. Import time, peak memory, query and restart time on generated files.
--kill ends the process at several moments of an import and while saving, then checks the library."""
import ctypes, http.client, json, os, random, secrets, statistics, subprocess, sys, tempfile, threading, time
from ctypes import wintypes
from pathlib import Path
from urllib.parse import urlsplit
from gate import BUILD, EXE

class Counters(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD)] + [(n, ctypes.c_size_t) for n in
        ("peak", "now", "a", "b", "c", "d", "page", "peak_page")]
def memory(child):
    c = Counters(); c.cb = ctypes.sizeof(c)
    ctypes.windll.psapi.GetProcessMemoryInfo(wintypes.HANDLE(int(child._handle)), ctypes.byref(c), c.cb)
    return round(c.peak / 2**20), round(c.now / 2**20)

TOPICS = "badge backup boiler bridge budget camera canteen carrier ceiling charter circuit cleaner contract courier database desk drainage elevator escort exhibit fence filter forklift furnace garden generator grant handover harbour holiday insurance invoice keycard kitchen ladder laundry ledger library licence locker mailroom meter mirror museum notice orchard parcel parking passport patrol permit pipeline printer projector pump quarry radio railing recycling register roof router safety sample scaffold sensor shelter shuttle signage sprinkler storage survey switch telephone ticket timber toolbox tower tractor training turbine uniform vaccine vehicle ventilation visitor voucher warehouse warranty waste window workshop".split()
VERBS = "approve inspect record replace label close reopen photograph count test clean return seal escort schedule".split()
def generate(folder, n):
    r = random.Random(99)
    for i in range(n):
        lines = [f"Site note {i}. Reference ZX-{i:05d}."]
        for _ in range(r.randint(8, 40)):
            a, b, c = r.sample(TOPICS, 3)
            lines.append(f"{r.choice(VERBS).capitalize()} the {a} {b} before the {c} team arrives, within {r.randint(2, 90)} {r.choice(['hours', 'days'])}.")
        p = folder / f"Area {i % 40}" / f"note-{i}.txt"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(" ".join(lines), encoding="utf8")

class App:
    def __init__(self, base, folder, env):
        start = time.perf_counter()
        self.child = subprocess.Popen([EXE, "personal", folder], cwd=base, env=env, stdout=subprocess.PIPE, text=True)
        line = self.child.stdout.readline().strip()
        assert line, "did not start"
        url = urlsplit(line)
        self.port, self.cookie = url.port, ""
        self("/api/personal/start", {"code": url.fragment.split("=", 1)[1]})
        self.ready = time.perf_counter() - start
    def __call__(self, path, body):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=900)
        c.request("POST", path, json.dumps(body), {"Cookie": self.cookie, "Content-Type": "application/json"})
        r = c.getresponse(); data = r.read()
        if r.getheader("Set-Cookie"): self.cookie = r.getheader("Set-Cookie").split(";")[0]
        assert r.status == 200, (r.status, data[:200])
        return json.loads(data)
    def lib(self, action, id=""): return self("/api/library", {"action": action, "id": id})
    def kill(self): self.child.kill(); self.child.wait(20)

def main():
    n = int(sys.argv[1])
    base = Path(tempfile.mkdtemp(dir=BUILD, prefix="scale-")); folder = base / "Library"
    generate(folder, n)
    env = dict(os.environ, VAULTSEARCH_STATE_DIR=str(base / "state"), VAULTSEARCH_PASSPHRASE=secrets.token_hex(24))
    app = App(base, folder, env)
    if "--kill" in sys.argv: return kill(app, base, folder, env, n)
    idle = memory(app.child)[1]
    t = time.perf_counter(); report = app.lib("import"); took = time.perf_counter() - t
    assert len(report["items"]) == n and all(r["state"] == "indexed" for r in report["report"])
    peak = memory(app.child)[0]
    r = random.Random(4); times, first = [], 0
    for _ in range(40):
        i = r.randrange(n)
        t = time.perf_counter(); hits = app("/api/search", {"query": f"What does note ZX-{i:05d} say?", "mode": "hybrid"})["results"]
        times.append((time.perf_counter() - t) * 1000); first += hits[0]["id"].endswith(f"/note-{i}.txt")
    t = time.perf_counter(); assert not any(x["change"] != "unchanged" for x in app.lib("preview")["report"]); preview = time.perf_counter() - t
    (folder / "Area 1/added.txt").write_text("One late addition about the marmalade festival.")
    t = time.perf_counter(); app.lib("apply", app.lib("preview")["preview"]); one = time.perf_counter() - t
    app.kill()
    app = App(base, folder, env)
    assert len(app.lib("list")["items"]) == n + 1
    size = sum(p.stat().st_size for p in (base / "personal-vault").rglob("*") if p.is_file()) / 2**20
    print(json.dumps(dict(files=n, import_s=round(took, 1), idle_mb=idle, peak_mb=peak, query_median_ms=round(statistics.median(times)), query_max_ms=round(max(times)),
        reference_first=f"{first}/40", preview_s=round(preview, 1), add_one_file_s=round(one, 1), restart_s=round(app.ready, 1), after_restart_mb=memory(app.child)[1], index_mb=round(size, 1))))
    app.kill()

def kill(app, base, folder, env, n):
    late = folder.parent / "late"; late.mkdir()
    for p in list(folder.rglob("*.txt"))[n // 5:]:  # a saved library first, then a large addition
        q = late / p.relative_to(folder); q.parent.mkdir(parents=True, exist_ok=True); p.rename(q)
    kept = len(app.lib("import")["items"])
    for p in late.rglob("*.txt"): p.rename(folder / p.relative_to(late))
    for when in ("Scanning", 0.05, 0.4, 0.8, "Saving", "Saving", "Saving"):
        def work():
            try: app.lib("import")
            except (OSError, http.client.HTTPException): pass
        job = threading.Thread(target=work); job.start()
        while job.is_alive():
            p = app.lib("progress")
            if p["phase"] == when or (isinstance(when, float) and p["phase"] == "Reading" and p["done"] >= when * n): break
            time.sleep(0.001)
        if when == "Saving": time.sleep(random.random() * 0.25)
        app.kill(); job.join()
        app = App(base, folder, env)
        items = len(app.lib("list")["items"])
        assert items in (kept, n), (when, items)
        hits = app("/api/search", {"query": "forklift inspection"})["results"]
        assert hits and app.lib("verify", hits[0]["id"])["state"] == "matched"
        left = [p.name for p in (base / "personal-vault").rglob("*") if ".tmp" in p.name]
        print("killed at", when, "->", items, "files, library opens and searches. Leftover temporary files:", len(left), flush=True)
        if items == n: app.lib("import"); break
    if len(app.lib("list")["items"]) != n: assert len(app.lib("import")["items"]) == n
    outcomes = {}  # end it repeatedly around the short moment in which the index is replaced
    for turn in range(12):
        for i in range(60): (folder / f"extra-{i}.txt").write_text(f"Extra {i} turn {turn}. " + "Forklift inspection notes. " * 30)
        def work():
            try: app.lib("import")
            except (OSError, http.client.HTTPException): pass
        job = threading.Thread(target=work); job.start()
        while job.is_alive() and app.lib("progress")["phase"] != "Saving": pass
        time.sleep(turn * 0.012); app.kill(); job.join()
        app = App(base, folder, env)
        items = app.lib("list")["items"]
        fresh = sum(app("/api/document", {"id": x["relative"]})["text"].startswith(f"Extra {x['relative'][6:-4]} turn {turn}.") for x in items if x["relative"].startswith("extra-"))
        assert len(items) in (n, n + 60) and fresh in (0, 60), (len(items), fresh)  # all or nothing
        outcomes["saved" if fresh else "not saved"] = outcomes.get("saved" if fresh else "not saved", 0) + 1
    print("killed 12 times around saving, always all or nothing:", outcomes)
    app.kill()
    print("PASS interrupted imports, final library complete:", n)

if __name__ == "__main__": main()
