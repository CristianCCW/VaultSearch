"""Elasticsearch or OpenSearch for rankleak, over plain HTTP. Copy it as a start for your own adapter."""
import json
import urllib.request


class ElasticSearch:
    """One index with a field `mine`; the search filters on it, as many applications do. Creates and deletes `index`."""

    def __init__(self, url, index, visible, hidden=()):
        self.url, self.index = url.rstrip("/"), index
        self.call("PUT", f"/{index}", {"settings": {"number_of_shards": 1, "number_of_replicas": 0},
                                       "mappings": {"properties": {"body": {"type": "text"}, "mine": {"type": "boolean"}}}})
        for texts, mine in ((visible, True), (hidden, False)):
            for text in texts:
                self.call("POST", f"/{index}/_doc", {"body": text, "mine": mine})
        self.call("POST", f"/{index}/_refresh")

    def call(self, method, path, body=None):
        data = None if body is None else json.dumps(body).encode()
        request = urllib.request.Request(self.url + path, data, {"Content-Type": "application/json"}, method=method)
        with urllib.request.urlopen(request, timeout=60) as answer:
            return json.load(answer)

    def search(self, query):
        found = self.call("POST", f"/{self.index}/_search", {"size": 100, "_source": False, "query": {"bool": {
            "must": {"match": {"body": query}}, "filter": {"term": {"mine": True}}}}})
        return [hit["_id"] for hit in found["hits"]["hits"]]

    def add(self, text):
        return self.call("POST", f"/{self.index}/_doc?refresh=true", {"body": text, "mine": True})["_id"]

    def remove(self, i):
        self.call("DELETE", f"/{self.index}/_doc/{i}?refresh=true")
        # Deleted pages count in the ranking until files are merged. Fine on a test system, expensive on a large one.
        self.call("POST", f"/{self.index}/_forcemerge?max_num_segments=1")
        self.call("POST", f"/{self.index}/_refresh")

    def close(self):
        self.call("DELETE", f"/{self.index}")
