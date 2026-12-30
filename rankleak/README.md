# rankleak

Does your search tell people what is in documents they may not open? One Python file, nothing to install.

```sh
python rankleak.py
```

```
Rank everything, then remove what is forbidden
LEAK: 4 of 6 words
  words found in documents out of sight: larkspur, reno, acquisition, brightwater

Rank only what the reader may open
NO LEAK FOUND: 6 words tested. Other channels, such as response time, were not.
```

[See the idea in your browser](https://cristianccw.github.io/VaultSearch/). In short: BM25 weighs a word by how many documents hold it. If hidden documents are counted, the order of visible results says something about them.

## Test your own search

Use a **test system that you are allowed to test**. `probe` adds some hundred pages and removes them again.

Write `adapter.py` with three functions that act as a person with few rights:

```python
def search(query): ...   # ids of the results this person sees, best first, 40 if possible; words are alternatives (OR)
def add(text): ...       # adds a page this person can see, waits until it is searchable, returns its id
def remove(id): ...      # deletes that page
```

Put words from hidden documents, and some that are nowhere, in `words.txt`. Then:

```sh
python rankleak.py adapter.py words.txt      # exit code 0: no leak found, 1: leak, 2: inconclusive
```

## Hybrid or vector search

Do not rely on `probe` there. It usually says INCONCLUSIVE, because embeddings move its pages too. Use `compare`, which works with any ranking. You need a second copy of the test system without the hidden documents:

```python
from rankleak import compare
print(compare(search_full, search_without_hidden, queries))
```

Both search as the same person. Every difference is an influence of hidden documents.

## Fixing a leak

[FIXES.md](FIXES.md) compares six common designs on Elasticsearch and OpenSearch. A filter on a shared index leaks. An index per access rule does not.

## What an answer means

- **LEAK**: the made-up word was above the real one on every one of the planted pages, and the control words showed no such difference.
- **NO LEAK FOUND**: for these words and this channel only. It does not cover response time, result counts, suggestions or error messages.
- **INCONCLUSIVE**: the test could not work here. This is not a pass.

## What it was tested on

SQLite FTS5 and small rankings written for the tests, with ties in several orders, short result lists, random order and a hybrid of keywords and invented vectors. `test_elastic.py` runs it against real Elasticsearch and OpenSearch servers with a filter on a shared index; see the [last results](https://github.com/CristianCCW/VaultSearch/actions/workflows/rankleak.yml). It has not been tried on Postgres extensions or hosted services yet. Reports with an adapter are very welcome.

[elastic.py](elastic.py) is an adapter to copy. Lucene keeps counting deleted pages for a while. One run is not affected, because it uses each word once, but start the next run with a new index. rankleak tells you when this applies.

Sharded engines may count words per shard, which can hide a leak or make the probe inconclusive.

## Credit

The weakness was described by [Büttcher and Clarke in 2005](https://www.usenix.org/conference/fast-05/security-model-full-text-file-system-search-multi-user-environments) and shown on Elasticsearch and hosted services by [Wang and others in 2017](https://stressattack.github.io). This is an independent, small implementation for testing your own systems. Built with AI assistance. MIT License.
