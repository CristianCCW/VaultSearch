"""Finds a name that occurs once in a library of long files: whole articles of SQuAD 2.0.

    python tools/names_bench.py dev|test [--exe FILE]

Settings were chosen on the articles of "dev". See docs/answers.md."""
import argparse, collections, os, random, re, secrets, tempfile
from pathlib import Path
import answers_bench, gate


def names(texts):
    """Up to 100 single names and 60 pairs, each in one place of one file."""
    words = collections.Counter(w.lower() for t in texts.values() for w in re.findall(r"\w+", t))
    def pick(pattern, once, count):
        seen = collections.Counter(x for t in texts.values() for x in re.findall(pattern, t))
        found = sorted(x for x, n in seen.items() if n == 1 and once(x))
        random.Random(3).shuffle(found)
        return found[:count]
    return {"single names": pick(r"\b[A-Z][a-z]{4,}\b", lambda x: words[x.lower()] == 1, 100),
            "first and last names": pick(r"\b[A-Z][a-z]{3,} [A-Z][a-z]{4,}\b", lambda x: any(words[w.lower()] == 1 for w in x.split()), 60)}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("part", choices=["dev", "test"])
    ap.add_argument("--exe", type=Path)
    a = ap.parse_args()
    if a.exe: gate.EXE = a.exe.resolve()
    base = Path(tempfile.mkdtemp(dir=gate.BUILD, prefix="names-")); folder = base / "Library"; folder.mkdir()
    texts = {}
    for article in answers_bench.articles(a.part):
        name = "".join(c for c in article["title"] if c.isalnum() or c in "_- ") + ".txt"
        texts[name] = "\n\n".join(p["context"].strip() for p in article["paragraphs"])
        (folder / name).write_text(texts[name], encoding="utf8", newline="\n")
    env = dict(os.environ, VAULTSEARCH_STATE_DIR=str(base / "state"), VAULTSEARCH_PASSPHRASE=secrets.token_hex(24))
    with gate.server(base, folder, env) as req:
        files = len(req("/api/library", {"action": "import"})["items"])
        print(f"{a.part}: {files} files, {sum(map(len, texts.values())) // files // 1000} thousand characters each on average")
        for kind, queries in names(texts).items():
            first = shown = strong = 0
            for q in queries:
                r = req("/api/search", {"query": q, "mode": "hybrid"})
                top = r["results"][0] if r["results"] else None
                holds = lambda text: all(w in text for w in q.split())
                first += bool(top) and holds(texts[top["id"]])
                shown += bool(top) and holds("".join(p["text"] for p in top["snippet"]))
                strong += r["state"] == "strong"
            print(f"  {len(queries)} {kind}: right file first {first}, name visible in the result {shown}, strong match {strong}")


if __name__ == "__main__": main()
