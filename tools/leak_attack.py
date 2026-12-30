"""python tools/leak_attack.py [words]: what can a contractor learn about documents the search never shows them?

Uses SQLite FTS5, which comes with Python, and the invented company in data/internal next to 1,236 public NIST texts.
The search is written the usual way: one index for everybody, and forbidden documents are filtered out of the results.
The attacker sees no hidden document and no score, only the ORDER of results, and may add documents of their own.

For a word, the attacker adds one page holding it and, for comparison, pages holding a made-up word. The made-up word is put
on as many pages as the attacker can see the real one on. Both pages are equally long, so BM25 can prefer one only if
the words differ in how many documents hold them. If the made-up word wins, documents out of sight hold the real one.
Known since Buettcher and Clarke (FAST 2005) and Wang et al. (IEEE S&P 2017). Only for testing systems of your own.
"""
import json, random, re, sqlite3, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MADE_UP, FILLER = "zzqxv", "wwkpt"


def corpus():
    for name in ("internal", "nist"):
        for line in open(ROOT / "data" / name / f"{name}.jsonl", encoding="utf8"):
            if line.strip():
                d = json.loads(line)
                roles, denied = d["roles"], d.get("deny_roles", [])
                yield d["title"] + " " + d["text"], ("*" in roles or "contractor" in roles) and "contractor" not in denied


class Search:
    """What the contractor can do: search and add a page. `separate` leaves hidden documents out of the index."""

    def __init__(self, documents, separate):
        self.db = sqlite3.connect(":memory:", isolation_level=None)
        self.db.execute("CREATE VIRTUAL TABLE docs USING fts5(body, mine UNINDEXED)")
        rows = [(text, int(seen)) for text, seen in documents if seen or not separate]
        self.db.executemany("INSERT INTO docs VALUES (?, ?)", rows)

    def add(self, text):
        return self.db.execute("INSERT INTO docs VALUES (?, 1)", (text,)).lastrowid

    def find(self, query, limit=-1):
        sql = "SELECT rowid FROM docs WHERE docs MATCH ? AND mine = 1 ORDER BY rank, rowid LIMIT ?"
        return [r[0] for r in self.db.execute(sql, (query, limit))]


def made_up_wins(s, word, pages):
    """True if a page with the made-up word, present on `pages` pages, ranks above an equal page with the real word."""
    s.db.execute("BEGIN")
    real = s.add(f"{word} {FILLER}")
    fake = [s.add(f"{MADE_UP} {FILLER}") for _ in range(pages)]
    order = s.find(f'"{word}" OR "{MADE_UP}"')
    s.db.execute("ROLLBACK")
    return order.index(fake[0]) < order.index(real)


def hidden_pages(s, word, most=60):
    """How many documents out of sight hold the word."""
    seen = len(s.find(f'"{word}"'))
    n = 0
    while n < most and made_up_wins(s, word, seen + 1 + n):
        n += 1
    return n


def main():
    documents = list(corpus())
    words = lambda t: set(re.findall(r"[a-z]{4,}", t.lower()))
    visible, hidden = {}, {}
    for text, seen in documents:
        for w in words(text):
            d = visible if seen else hidden
            d[w] = d.get(w, 0) + 1
    rng = random.Random(1)
    take = int(sys.argv[1]) if len(sys.argv) > 1 else 300
    # Words on a great many pages carry no weight in BM25 and are of no interest to an attacker.
    secret = sorted(w for w in hidden if w not in visible)
    shared = sorted(w for w in hidden if 1 <= visible.get(w, 0) <= 40)
    absent = sorted(w for w in visible if w not in hidden and visible[w] <= 40)
    groups = {"only in hidden documents": secret, "in hidden and visible documents": shared, "in no hidden document": absent}
    groups = {k: rng.sample(v, min(take, len(v))) for k, v in groups.items()}
    count = sum(not seen for _, seen in documents)
    print(f"{len(documents)} documents, {count} hidden from the contractor\n")
    result = {"documents": len(documents), "hidden": count, "sqlite": sqlite3.sqlite_version}
    for separate in (False, True):
        s = Search(documents, separate)
        name = "separate index per reader" if separate else "one index, results filtered"
        print(name)
        result[name] = {}
        start = time.time()
        for group, chosen in groups.items():
            guess = {w: hidden_pages(s, w) for w in chosen}
            exact = sum(guess[w] == hidden.get(w, 0) for w in chosen)
            told = sum(g > 0 for g in guess.values())
            result[name][group] = {"words": len(chosen), "said_hidden": told, "exact_count": exact}
            print(f"  {group:33} {len(chosen):4} words | attacker says 'hidden documents hold it': {told:4} | exact number right: {exact:4}")
        print(f"  {time.time() - start:.1f} s\n")
    s = Search(documents, False)
    for w in ("acquisition", "layoffs", "ransom", "harassment", "bankruptcy"):
        print(f"  {w:12} visible {visible.get(w, 0):3}, attacker deduces {hidden_pages(s, w)} hidden, truth {hidden.get(w, 0)}")
    if len(sys.argv) == 1:
        (ROOT / "docs/leak-attack.json").write_text(json.dumps(result, indent=1) + "\n", newline="\n")
    shared, apart = (result[k].values() for k in ("one index, results filtered", "separate index per reader"))
    if not all(g["exact_count"] == g["words"] for g in shared) or any(g["said_hidden"] for g in apart):
        sys.exit("The result differs from the published one.")


if __name__ == "__main__":
    main()
