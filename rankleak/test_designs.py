"""Which ways to add permissions to Elasticsearch or OpenSearch leak through the ranking, and which do not?

Needs a server: RANKLEAK_URL=http://localhost:9200 python -m unittest test_designs. Skipped otherwise.
Each design is built twice, with and without the hidden documents, and searched by the same person with few rights.
"""
import json, os, unittest, urllib.request, uuid

from rankleak import LEAK, NOT_FOUND, compare
from test_rankleak import HIDDEN, VISIBLE

URL = os.environ.get("RANKLEAK_URL", "").rstrip("/")
QUERIES = [" ".join(t.split()[a:a + 5]) for t in VISIBLE + HIDDEN for a in (3, 12)]


def call(method, path, body=None, lines=None):
    data = lines.encode() if lines else None if body is None else json.dumps(body).encode()
    kind = "application/x-ndjson" if lines else "application/json"
    with urllib.request.urlopen(urllib.request.Request(URL + path, data, {"Content-Type": kind}, method=method), timeout=60) as answer:
        return json.load(answer)


@unittest.skipUnless(URL, "RANKLEAK_URL is not set")
class Designs(unittest.TestCase):
    def index(self, pages, similarity="BM25", shards=1):
        name = "designs-" + uuid.uuid4().hex[:10]
        call("PUT", f"/{name}", {"settings": {"number_of_shards": shards, "number_of_replicas": 0}, "mappings": {"properties": {
            "body": {"type": "text", "similarity": similarity}, "mine": {"type": "boolean"}, "n": {"type": "integer"}}}})
        self.addCleanup(call, "DELETE", f"/{name}")
        if pages:
            call("POST", f"/{name}/_bulk?refresh=true", lines="".join(
                json.dumps({"index": {}}) + "\n" + json.dumps({"body": t, "mine": mine, "n": n}) + "\n" for n, (t, mine) in enumerate(pages)))
        return name

    def searcher(self, where, scores=True, dfs=False, filtered=True):
        def search(query):
            must = {"must": {"match": {"body": query}}}
            if filtered:
                must["filter"] = {"term": {"mine": True}}
            # Ties are broken by the page number, so that only the ranking itself can differ.
            hits = call("POST", f"/{where}/_search" + ("?search_type=dfs_query_then_fetch" if dfs else ""), {
                "size": 10, "query": {"bool": must}, "sort": [{"_score": "desc"}, {"n": "asc"}]})["hits"]["hits"]
            return [(h["_source"]["body"], h["sort"][0]) if scores else h["_source"]["body"] for h in hits]
        return search

    def judge(self, name, build, expected, **how):
        order = compare(build(True, scores=False), build(False, scores=False), QUERIES)
        score = compare(build(True, scores=True), build(False, scores=True), QUERIES)
        changed = [len(getattr(r, "changed", [])) for r in (order, score)]
        print(f"\ndesign: {name}: {score.verdict}, {changed[0]} of {len(QUERIES)} answers in another order, {changed[1]} with another score")
        self.assertEqual(score.verdict, expected, score)
        return changed

    mine = [(t, True) for t in VISIBLE]
    all = mine + [(t, False) for t in HIDDEN]

    def test_1_filter(self):
        order, _ = self.judge("shared index, filter in the query", lambda full, scores: self.searcher(
            self.index(self.all if full else self.mine), scores), LEAK)
        self.assertGreater(order, 0, "hiding the scores would have been enough")

    def test_2_filtered_alias(self):
        def build(full, scores):
            name = self.index(self.all if full else self.mine)
            call("POST", "/_aliases", {"actions": [{"add": {"index": name, "alias": name + "-mine", "filter": {"term": {"mine": True}}}}]})
            return self.searcher(name + "-mine", scores, filtered=False)
        self.judge("shared index, alias with a filter", build, LEAK)

    def test_3_more_shards(self):
        self.judge("shared index with 3 shards, filter in the query", lambda full, scores: self.searcher(
            self.index(self.all if full else self.mine, shards=3), scores, dfs=True), LEAK)

    def test_4_index_per_rule(self):
        def build(full, scores):
            names = [self.index(self.mine[::2]), self.index([(t, m) for t, m in self.mine[1::2]])]
            if full:
                self.index([(t, False) for t in HIDDEN])  # on the same server, never named in this person's search
            return self.searcher(",".join(names), scores, filtered=False)
        self.judge("one index per access rule, search only the permitted ones", build, NOT_FOUND)

    def test_5_index_per_rule_with_common_statistics(self):
        def build(full, scores):
            names = [self.index(self.mine[::2]), self.index(self.mine[1::2])]
            if full:
                self.index([(t, False) for t in HIDDEN])
            return self.searcher(",".join(names), scores, dfs=True, filtered=False)
        self.judge("the same with dfs_query_then_fetch", build, NOT_FOUND)

    def test_6_ranking_without_statistics(self):
        self.judge("shared index, filter, similarity set to boolean", lambda full, scores: self.searcher(
            self.index(self.all if full else self.mine, similarity="boolean"), scores), NOT_FOUND)


if __name__ == "__main__":
    unittest.main()
