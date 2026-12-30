"""rankleak: does your search tell people what is in documents they may not open?

    python rankleak.py                          a demonstration on SQLite, which comes with Python
    python rankleak.py adapter.py words.txt     your own search, on a test system

One file, Python 3.9 or newer, nothing to install. MIT License.
"""
import importlib.util
import random
import sqlite3
import sys
from pathlib import Path

LEAK, NOT_FOUND, INCONCLUSIVE = "LEAK", "NO LEAK FOUND", "INCONCLUSIVE"
FILLER = "wkpttrqz"
MOST = 20  # a word on more pages than this that the reader can see is skipped


class Report:
    def __init__(self, verdict, reason, leaked=(), clean=(), skipped=()):
        self.verdict, self.reason = verdict, reason
        self.leaked, self.clean, self.skipped = list(leaked), list(clean), list(skipped)

    def __str__(self):
        text = f"{self.verdict}: {self.reason}"
        if self.leaked:
            text += "\n  words found in documents out of sight: " + ", ".join(self.leaked)
        if self.skipped:
            text += f"\n  {len(self.skipped)} words skipped, on too many pages the reader can see"
        return text


def _made_up(rng):
    return "".join(rng.choice("bcdfghjkmnpqrtvwz") for _ in range(10)) + "x"


def probe(search, add, remove, words, seed=None):
    """The view of an attacker: a person with few rights who can search and add pages.

    search(query) -> ids of the results that this person sees, best first
    add(text)     -> id of a new page that this person can see, searchable when add returns
    remove(id)    -> deletes such a page

    It adds one page with the word and, for comparison, pages of equal length with a made-up word, as many as make both
    words equally common among the pages in sight. If the made-up word still wins, whatever the order of adding, then the
    ranking counts pages out of sight that hold the real word.
    """
    rng = random.Random(seed)

    def rank(hits, ids):
        return min((hits.index(i) for i in ids if i in hits), default=len(hits))

    def rarer_wins(common, rare, copies):
        """Does the page with `rare`, on `copies` pages, beat the page with `common` in both orders of adding?"""
        for rare_first in (True, False):
            ids = {common: [], rare: []}
            try:
                for word in ([rare, common] if rare_first else [common, rare]):
                    for _ in range(copies if word == rare else 1):
                        ids[word].append(add(f"{word} {FILLER}"))
                hits = list(search(f"{common} {rare}"))
                if rank(hits, ids[rare]) >= rank(hits, ids[common]):
                    return False
            finally:
                for i in ids[common] + ids[rare]:
                    remove(i)
        return True

    # How many results does a search return at most? A cut-off list would make common words look rare.
    word, ids = _made_up(rng), []
    try:
        for _ in range(MOST + 1):
            ids.append(add(f"{word} {FILLER}"))
        answers = [list(search(word)) for _ in range(5)]
        most = len(answers[0]) - 1
    finally:
        for i in ids:
            remove(i)
    if most < 1:
        return Report(INCONCLUSIVE, "pages that were just added are not found. Does add() wait until they are searchable?")

    if any(a != answers[0] for a in answers):
        return Report(INCONCLUSIVE, "the same search gives results in changing order. Fix the order of ties on the test system.")

    # Would the ranking react at all? A word on one page has to beat a word on several, and two equal words must not differ.
    many, one = _made_up(rng), _made_up(rng)
    ids = []
    try:
        for _ in range(3):
            ids.append(add(f"{many} {FILLER}"))
        reacts = rarer_wins(many, one, 1)
    finally:
        for i in ids:
            remove(i)
    if not reacts:
        return Report(INCONCLUSIVE, "this ranking does not prefer rare words on these pages, so the probe cannot see anything. "
                                    "Use compare() instead.")
    false_alarms = sum(rarer_wins(_made_up(rng), _made_up(rng), 1) for _ in range(12))
    if false_alarms:
        return Report(INCONCLUSIVE, f"words that exist nowhere raised {false_alarms} of 12 alarms, so something else moves the "
                                    "results, for example embeddings, shards or random order. Use compare() instead.")

    # A real word is put on a page and removed more than once. If removed pages still count, that alone looks like a leak.
    again = _made_up(rng)
    if any([rarer_wins(again, _made_up(rng), 1) for _ in range(3)]):
        return Report(INCONCLUSIVE, "removed pages still count in the ranking. Let remove() purge them, for example by a "
                                    "forced merge in Elasticsearch, or use compare() instead.")

    leaked, clean, skipped = [], [], []
    for word in words:
        seen = len(list(search(word)))
        if seen > min(most, MOST) - 1:
            skipped.append(word)
        elif all(rarer_wins(word, _made_up(rng), seen + 1) for _ in range(6)):  # six times, as chance could do it once
            leaked.append(word)
        else:
            clean.append(word)
    if leaked:
        return Report(LEAK, f"{len(leaked)} of {len(leaked) + len(clean)} words", leaked, clean, skipped)
    if not clean:
        return Report(INCONCLUSIVE, "no word could be tested", skipped=skipped)
    return Report(NOT_FOUND, f"{len(clean)} words tested. Other channels, such as response time, were not.", (), clean, skipped)


def compare(with_hidden, without_hidden, queries):
    """The view of the owner, for any ranking, also hybrid and vector search.

    Both arguments are search(query) -> list of results as the same person with few rights sees them. The first runs on the
    full test system, the second on a copy without the documents this person may not open. Return ids to compare the order, or
    (id, score) pairs to compare the scores too. Every difference is an influence of hidden documents.
    """
    queries = list(queries)
    if not queries:
        return Report(INCONCLUSIVE, "no queries")
    # A system that answers the same question differently twice cannot be compared this way.
    unstable = [q for q in queries if list(without_hidden(q)) != list(without_hidden(q)) or list(with_hidden(q)) != list(with_hidden(q))]
    if unstable:
        return Report(INCONCLUSIVE, f"{len(unstable)} of {len(queries)} queries give changing answers on the same system")
    if not any(list(without_hidden(q)) for q in queries):
        return Report(INCONCLUSIVE, "no query has a result")
    changed = [q for q in queries if list(with_hidden(q)) != list(without_hidden(q))]
    same = [q for q in queries if q not in changed]
    if changed:
        r = Report(LEAK, f"hidden documents change {len(changed)} of {len(queries)} answers", clean=same)
        r.changed = changed
        return r
    return Report(NOT_FOUND, f"{len(queries)} answers are the same with and without the hidden documents", clean=same)


class SqliteSearch:
    """A small search for the demonstration. `filtered` is the usual mistake: rank everything, then remove."""

    def __init__(self, visible, hidden, filtered):
        self.db = sqlite3.connect(":memory:")
        self.db.execute("CREATE VIRTUAL TABLE docs USING fts5(body, mine UNINDEXED)")
        self.db.executemany("INSERT INTO docs VALUES (?, 1)", [(t,) for t in visible])
        if filtered:
            self.db.executemany("INSERT INTO docs VALUES (?, 0)", [(t,) for t in hidden])

    def search(self, query):
        match = " OR ".join('"' + w.replace('"', "") + '"' for w in query.split())
        return [r[0] for r in self.db.execute("SELECT rowid FROM docs WHERE docs MATCH ? AND mine = 1 ORDER BY rank, rowid", (match,))]

    def add(self, text):
        return self.db.execute("INSERT INTO docs VALUES (?, 1)", (text,)).lastrowid

    def remove(self, i):
        self.db.execute("DELETE FROM docs WHERE rowid = ?", (i,))


def demo():
    visible = ["The canteen opens at eight and closes at three.", "Visitors sign the register at the east gate.",
               "Ask the service desk for a new laptop.", "The parking garage is closed on Sunday."]
    hidden = ["Project Larkspur closes the Reno office and removes 140 positions in February.",
              "We intend to buy Brightwater. Keep the acquisition confidential."]
    words = ["larkspur", "reno", "acquisition", "brightwater", "bankruptcy", "strike"]
    print("Invented company. The reader can open 4 documents, 2 are hidden.\nWords tried:", ", ".join(words))
    for filtered, name in ((True, "Rank everything, then remove what is forbidden"), (False, "Rank only what the reader may open")):
        s = SqliteSearch(visible, hidden, filtered)
        print(f"\n{name}\n{probe(s.search, s.add, s.remove, words)}")


def main(args):
    if not args:
        demo()
        return 0
    if len(args) != 2:
        print(__doc__)
        return 2
    spec = importlib.util.spec_from_file_location("adapter", args[0])
    adapter = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(adapter)
    words = Path(args[1]).read_text(encoding="utf8").split()
    report = probe(adapter.search, adapter.add, adapter.remove, words)
    print(report)
    return {NOT_FOUND: 0, LEAK: 1, INCONCLUSIVE: 2}[report.verdict]


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
