"""Needs a server: RANKLEAK_URL=http://localhost:9200 python -m unittest test_elastic. Skipped otherwise."""
import os, unittest, uuid

from elastic import ElasticSearch
from rankleak import INCONCLUSIVE, LEAK, NOT_FOUND, compare, probe
from test_rankleak import HIDDEN, SECRET, SEEN, VISIBLE


@unittest.skipUnless(os.environ.get("RANKLEAK_URL"), "RANKLEAK_URL is not set")
class Elastic(unittest.TestCase):
    def start(self, hidden, kind=ElasticSearch):
        s = kind(os.environ["RANKLEAK_URL"], "rankleak-test-" + uuid.uuid4().hex[:8], VISIBLE, hidden)
        self.addCleanup(s.close)
        return s

    chosen = sorted(w for w in SECRET if w not in SEEN)[::40] + sorted(w for w in SEEN if w not in SECRET)[::12]

    def test_filter_on_a_shared_index(self):
        s = self.start(HIDDEN)
        report = probe(s.search, s.add, s.remove, self.chosen, seed=1)
        print("\nshared index with a filter:", report)
        self.assertEqual(report.verdict, LEAK)
        self.assertEqual(set(report.leaked), {w for w in self.chosen if SECRET[w]})

    def test_index_without_hidden_documents(self):
        s = self.start([])
        report = probe(s.search, s.add, s.remove, self.chosen, seed=1)
        print("\nseparate index:", report)
        self.assertEqual(report.verdict, NOT_FOUND)

    def test_deleted_pages_without_a_merge(self):
        class Lazy(ElasticSearch):
            def remove(self, i):
                self.call("DELETE", f"/{self.index}/_doc/{i}?refresh=true")
        s = self.start([], Lazy)
        report = probe(s.search, s.add, s.remove, self.chosen, seed=1)
        print("\nseparate index, deleted pages not merged:", report)
        self.assertNotEqual(report.verdict, LEAK)

    def test_compare(self):
        full, alone = self.start(HIDDEN), self.start([])
        # Ids differ between two indexes, so compare the text.
        def texts(s):
            def search(query):
                found = s.call("POST", f"/{s.index}/_search", {"size": 10, "query": {"bool": {
                    "must": {"match": {"body": query}}, "filter": {"term": {"mine": True}}}}})
                return [h["_source"]["body"] for h in found["hits"]["hits"]]
            return search
        queries = [" ".join(t.split()[a:a + 5]) for t in VISIBLE + HIDDEN for a in (3, 12)]
        report = compare(texts(full), texts(alone), queries)
        print("\ncompare:", report)
        self.assertEqual(report.verdict, LEAK)


if __name__ == "__main__":
    unittest.main()
