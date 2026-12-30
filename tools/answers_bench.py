"""Whole libraries made from the articles of SQuAD 2.0, whose questions were written by people unconnected to this project.
Half of the questions have an answer in the article, the other half only look as if they had.

    python tools/answers_bench.py dev|test [--exe FILE] [--json FILE]

Articles with an even number are for choosing settings (dev), the others for the test. The question sample is fixed.
Downloads the data set once (4 MB, CC BY-SA 4.0) into the ignored folder beir/. See docs/answers.md."""
import argparse, hashlib, json, os, random, re, secrets, statistics, tempfile, time, urllib.request
from pathlib import Path
import gate

URL = "https://rajpurkar.github.io/SQuAD-explorer/dataset/dev-v2.0.json"
SHA = "80a5225e94905956a6446d296ca1093975c4d3b3260f1d6c8f68bc2ab77182d8"
EACH = 500  # questions of each kind
flat = lambda s: re.sub(r"\W+", " ", s).casefold().strip()


def articles(part):
    file = gate.ROOT / "beir" / "squad-dev-v2.0.json"
    if not file.exists():
        file.parent.mkdir(exist_ok=True)
        file.write_bytes(urllib.request.urlopen(URL, timeout=60).read())
    data = file.read_bytes()
    assert hashlib.sha256(data).hexdigest() == SHA, "other data than expected"
    return [a for i, a in enumerate(json.loads(data)["data"]) if i % 2 == (part == "test")]


def library(folder, part):
    """A file holds four paragraphs, like a page or two of notes. Its name says only which article it is from."""
    questions = []
    for a in articles(part):
        title = "".join(c for c in a["title"] if c.isalnum() or c in "_- ")
        for k in range(0, len(a["paragraphs"]), 4):
            name, group = f"{title} {k // 4 + 1}.txt", a["paragraphs"][k:k + 4]
            (folder / name).write_text("\n\n".join(p["context"].strip() for p in group), encoding="utf8", newline="\n")
            questions += [(q["question"].strip(), name, [x["text"] for x in q["answers"]]) for p in group for q in p["qas"]]
    pick = random.Random(7)
    return pick.sample([q for q in questions if q[2]], EACH) + pick.sample([q for q in questions if not q[2]], EACH)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("part", choices=["dev", "test"])
    ap.add_argument("--exe", type=Path)
    ap.add_argument("--json", type=Path)
    a = ap.parse_args()
    if a.exe: gate.EXE = a.exe.resolve()
    base = Path(tempfile.mkdtemp(dir=gate.BUILD, prefix="answers-")); folder = base / "Library"; folder.mkdir()
    questions = library(folder, a.part)
    env = dict(os.environ, VAULTSEARCH_STATE_DIR=str(base / "state"), VAULTSEARCH_PASSPHRASE=secrets.token_hex(24))
    rows, texts = [], {}
    with gate.server(base, folder, env) as req:
        files = len(req("/api/library", {"action": "import"})["items"])
        for q, source, answers in questions:
            start = time.perf_counter()
            r = req("/api/search", {"query": q, "mode": "hybrid", "limit": 10})
            row = dict(question=q, answers=answers, state=r["state"], said=r.get("answer"), ms=(time.perf_counter() - start) * 1000, right=False, rank=0)
            for i, h in enumerate(r["results"]):
                if h["id"] not in texts: texts[h["id"]] = req("/api/document", {"id": h["id"]})["text"].encode()
                passage = flat(texts[h["id"]][slice(*h["passage"])].decode(errors="replace"))
                if h["id"] == source and any(flat(x) in passage for x in answers): row["rank"] = i + 1
            row["right"] = row["rank"] == 1
            # The words named as the answer count if they and an answer given by the annotators contain each other.
            row["named"] = bool(row["said"]) and any(flat(x) in flat(row["said"]) or flat(row["said"]) in flat(x) for x in answers if flat(row["said"]))
            rows.append(row)
    yes, no = [r for r in rows if r["answers"]], [r for r in rows if not r["answers"]]
    strong = lambda rs: sum(r["state"] == "strong" for r in rs)
    print(f"{a.part}: {files} files, {len(yes)} questions with an answer, {len(no)} without")
    print("  passage with the answer first          ", sum(r["right"] for r in yes))
    print("  ... shown as a strong match            ", strong([r for r in yes if r["right"]]))
    print("  another passage shown as a strong match", strong([r for r in yes if not r["right"]]))
    print("  strong match without an answer         ", strong(no))
    print("  answer named, and right                ", sum(bool(r["said"]) for r in yes), sum(r["named"] for r in yes))
    print("  milliseconds, median and 95th percentile  %.0f %.0f" % (statistics.median(r["ms"] for r in rows), statistics.quantiles([r["ms"] for r in rows], n=20)[-1]))
    if a.json: a.json.write_text(json.dumps(rows, indent=1, ensure_ascii=False), encoding="utf8")


if __name__ == "__main__":
    main()
