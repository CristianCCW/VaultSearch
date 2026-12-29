"""python tools/reliability_bench.py before|after. One scored pass, see docs/reliability-protocol.md."""
import csv, hashlib, json, os, re, secrets, sys, tempfile
from pathlib import Path
from time import perf_counter
import gate
from reliability_corpus import create, name_of

KEY = gate.ROOT / "docs/reliability-key.tsv"
flat = lambda s: re.sub(r"\s+", " ", s).casefold()

def run(version):
    if version == "before": gate.EXE = gate.BUILD / "before-reliability.exe"
    base = Path(tempfile.mkdtemp(dir=gate.BUILD, prefix="rel-" + version + "-"))
    folder = base / "Library"
    create(folder)
    questions = []
    for i, row in enumerate(csv.DictReader(KEY.read_text(encoding="utf-8-sig").splitlines(), delimiter="\t")):
        questions += [(row["first question"], name_of(i), row["first answer"]), (row["second question"], name_of(i), row["second answer"]),
                      (row["unanswered"], None, None)]
    assert len(questions) == 60
    env = dict(os.environ, VAULTSEARCH_STATE_DIR=str(base / "state"), VAULTSEARCH_PASSPHRASE=secrets.token_hex(24))
    out = {"version": version, "exe": hashlib.sha256(gate.EXE.read_bytes()).hexdigest(), "key": hashlib.sha256(KEY.read_bytes()).hexdigest(), "rows": []}
    with gate.server(base, folder, env) as req:
        start = perf_counter()
        report = req("/api/library", {"action": "import"})
        out["import_s"] = round(perf_counter() - start, 1)
        out["not_indexed"] = [r for r in report["report"] if r["state"] != "indexed"]
        texts = {d["relative"]: req("/api/document", {"id": d["relative"]})["text"] for d in report["items"]}
        for i in range(20):  # the key must be true of the library that was really indexed
            a, b = questions[3*i][2], questions[3*i+1][2]
            holds = [n for n, t in texts.items() if flat(a) in flat(t) and flat(b) in flat(t)]
            assert name_of(i) in holds and (len(holds) == 1), (a, b, holds)
        for q, source, answer in questions:
            start = perf_counter()
            resp = req("/api/search", {"query": q, "mode": "hybrid", "limit": 10})
            ms = (perf_counter() - start) * 1000
            hits = resp["results"]
            ids = [h["id"] for h in hits]
            state = resp.get("state") or ("strong" if hits and not resp["weak"] else "none")
            row = dict(question=q, source=source, ids=ids, state=state, ms=round(ms, 1), rank=ids.index(source) + 1 if source in ids else 0)
            if hits:
                a, b = hits[0]["passage"]
                row["top"] = texts[ids[0]].encode()[a:b].decode(errors="replace")
            row["supported"] = bool(source and row["rank"] == 1 and flat(answer) in flat(row["top"]))
            out["rows"].append(row)
    rows = out["rows"]
    yes, no = [r for r in rows if r["source"]], [r for r in rows if not r["source"]]
    strong = lambda rs: sum(r["state"] == "strong" for r in rs)
    out["summary"] = dict(
        files=len(texts), top1=sum(r["rank"] == 1 for r in yes), top3=sum(0 < r["rank"] <= 3 for r in yes),
        mrr=round(sum(1 / r["rank"] for r in yes if r["rank"]) / len(yes), 4),
        supported_first=sum(r["supported"] for r in yes),
        warned_supported=sum(r["supported"] and r["state"] != "strong" for r in yes),
        strong_unsupported_positives=strong([r for r in yes if not r["supported"]]),
        strong_negatives=strong(no), mean_ms=round(sum(r["ms"] for r in rows) / 60, 1))
    (gate.BUILD / f"reliability-{version}.json").write_text(json.dumps(out, indent=1), encoding="utf8")
    print(version, out["import_s"], "s import, not indexed:", len(out["not_indexed"]), json.dumps(out["summary"]))

if __name__ == "__main__": run(sys.argv[1])
