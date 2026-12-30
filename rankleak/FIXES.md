# Permissions in Elasticsearch and OpenSearch: which designs leak through the ranking?

Six designs, each built with and without the documents that a person may not open. The same person asks both systems the same 98 questions. If anything differs, hidden documents had an influence.

| Design | Order changed | Scores changed | Result |
| --- | ---: | ---: | --- |
| Shared index, filter in the query | 25 of 98 | 97 of 98 | **leaks** |
| Shared index, alias with a filter | 25 of 98 | 97 of 98 | **leaks** |
| Shared index, 3 shards, filter in the query, `dfs_query_then_fetch` | 25 of 98 | 97 of 98 | **leaks** |
| One index per access rule, search only the permitted ones | 0 | 0 | no leak found |
| The same with `dfs_query_then_fetch` | 0 | 0 | no leak found |
| Shared index, filter in the query, `"similarity": "boolean"` | 0 | 0 | no leak found |

Elasticsearch 8.15.0 and OpenSearch 2.17.0 gave the same numbers, three times each with new indexes. Two systems that are alike gave no difference in any round. [Test](test_designs.py), [runs](https://github.com/CristianCCW/VaultSearch/actions/workflows/rankleak.yml).

## What this means

- **A filter protects the documents, not the statistics.** It decides which documents get a score. The score still uses how many documents in the index hold a word, permitted or not.
- **Hiding scores is not enough.** One answer in four came in another order.
- **An index per access rule works** if the application names only the permitted indexes in the search. It suits a limited number of rules. Thousands of small indexes are a burden of their own.
- **`boolean` similarity works because it has no statistics.** It also gives up what makes BM25 good: rare words and repeated words no longer count more. How much worse the results get was not measured here.

## Before you change anything

This matters if people with few rights can search next to secrets, above all if they can also add pages. If everybody may read everything, there is nothing to leak.

## Limits

- 49 invented documents, 39 of them hidden. A small collection makes the effect large. In a big one a single hidden document moves scores less, but the [probe](README.md) needs only a difference in order between its own pages.
- The filter is set by the application. The document-level security of either product was not tested. Elastic [writes](https://www.elastic.co/docs/deploy-manage/security/limitations) that its own does not change the statistics used for scoring.
- Only the ranking was tested, not response time, aggregations, suggestions, highlighting or vector search.
- Test your own system: versions and settings differ.
