# Measured results

Except where a note says otherwise, a command next to each figure repeats it. GitHub repeats the hidden-document check, SciFact and NFCorpus on every push.

## Influence of hidden documents

`vaultsearch leaks` (3 to 7 minutes) asks all 754 demo questions as each of the seven demo people and compares every answer with that of an index which never contained the documents hidden from that person.

| | One index, results filtered afterwards | VaultSearch |
| --- | --- | --- |
| Answers whose scores or documents differ | 5,242 of 5,278 | **0 of 5,278** |
| Answers with other documents or another order | 806 of 5,278 | **0 of 5,278** |

Only 17 to 39 of the 1,285 documents are hidden, depending on the person. They still shift nearly every score, because word statistics and document counts include them. The comparison uses the same ranking and filters the best 100 results.

### Does the time tell?

Results can be equal and the time they take can still differ. A shared index has one list of documents for each word, and the hidden ones are on it, so the more hidden documents contain a word, the longer a search for it takes. `vaultsearch bench --timing` measures this with 100,000 documents, half of them hidden, and words that are each in 20 visible documents. The percentage says how often a single search for the word took longer than one for a word that no hidden document contains. 50% is chance.

| Hidden documents with the word | One index: median | Took longer | VaultSearch: median | Took longer |
| ---: | ---: | ---: | ---: | ---: |
| 0 | 614 µs | 50% | 425 µs | 50% |
| 10 | 621 µs | 56% | 425 µs | 51% |
| 100 | 644 µs | 71% | 425 µs | 50% |
| 1,000 | 769 µs | 93% | 425 µs | 51% |
| 10,000 | 1,137 µs | 99% | 425 µs | 50% |
| 50,000 | 2,471 µs | 100% | 425 µs | 50% |

In four runs, the values for VaultSearch lay between 49.7% and 51.1%, without an order. It never opens the lists of a part that the person may not read.

What this does not show: the times were taken inside the program, on an idle laptop. A network adds noise, which someone can average away by asking often. The time still depends on how much a person may read, and on what other people ask at the same moment. Whether the mere amount of hidden documents can be noticed was not tested.

## Search quality on public benchmarks

[BEIR](https://github.com/beir-cellar/beir) collects search tests whose relevance judgements were made by people unconnected to this project. Three sets were chosen before measuring, small enough for a laptop and with questions or claims as queries; none was used to set anything in VaultSearch, and all three are reported. nDCG@10 rewards relevant documents near the top of the first ten results (1 is perfect).

| Test set | Documents | Questions | Keywords only (BM25) | Meaning only | VaultSearch | Gain over keywords, 95% interval |
| --- | --- | --- | --- | --- | --- | --- |
| SciFact (scientific claims) | 5,183 | 300 | 0.688 | 0.738 | **0.739** | +0.023 to +0.080 |
| NFCorpus (nutrition) | 3,633 | 323 | 0.327 | 0.377 | **0.383** | +0.042 to +0.071 |
| FiQA (personal finance) | 57,638 | 648 | 0.257 | 0.386 | **0.396** | +0.118 to +0.160 |

```sh
python tools/fetch_beir.py                      # 60 MB; needs only Python
vaultsearch beir beir/scifact beir/nfcorpus beir/fiqa      # minutes for the first two, 20 to 40 for FiQA
```

- The measurements were checked with trec_eval, the standard tool: all 15 agree to within 0.002. `--runs DIR` writes the result lists for your own check.
- The language models are pre-trained by others, who may have trained on public collections such as these.
- The second look changes little here (between -0.005 and +0.004). It earns its place on everyday questions, below: without it, the first result is right for 88% instead of 93% of the questions of the nine rounds, which it was chosen on. `vaultsearch eval` prints both. The glossary, made for security topics, makes almost no difference here.

### Next to well-known models

Makers of embedding models publish nDCG@10 for the same three sets in their model cards (read on December 30, 2026):

| | Parameters | SciFact | NFCorpus | FiQA |
| --- | ---: | ---: | ---: | ---: |
| **VaultSearch, the whole search** | 3 × 23 million | **0.739** | **0.383** | **0.396** |
| [bge-small-en-v1.5](https://huggingface.co/BAAI/bge-small-en-v1.5) | 33 million | 0.713 | 0.343 | 0.403 |
| [e5-base-v2](https://huggingface.co/intfloat/e5-base-v2) | 109 million | 0.719 | 0.354 | 0.399 |
| [bge-base-en-v1.5](https://huggingface.co/BAAI/bge-base-en-v1.5) | 109 million | 0.740 | 0.374 | 0.406 |
| [gte-base](https://huggingface.co/thenlper/gte-base) | 109 million | 0.762 | 0.379 | 0.408 |
| [bge-large-en-v1.5](https://huggingface.co/BAAI/bge-large-en-v1.5) | 335 million | 0.746 | 0.381 | 0.450 |

These are not equals. The other numbers are for a single model without keywords, and adding keywords could help those models too. The table shows what a search reaches with 72 MB of models, on a processor without a graphics card: about as much as one model of 109 million parameters.

## The demo's own questions

754 questions about the demo documents, searched with an identity that may read everything. These are weaker evidence than the benchmarks, because the project made and graded them itself. The main test is a series of rounds. In each, another language model (Qwen3 4B) wrote 30 questions from randomly chosen documents, in the words of someone who does not know the official terms. The first result was then read against each question and graded right or wrong. After most rounds the causes of the misses were fixed, and the next round used new questions.

| Round | First result right | Note |
| --- | --- | --- |
| 1 | 26 of 30 | |
| 2 | 22 of 30 | rare numbers added |
| 3 | 27 of 30 | descriptions added; some questions repeat earlier rounds |
| 4, 5, 6 | 26, 25, 26 of 30 | questions close to an earlier one were left out; second look added before round 6 |
| 7 | 19 of 30 | same filter, which by now left mostly vague questions |
| 8 | **27 of 30** | exactly as generated |
| 9 | **29 of 30** | exactly as generated, nothing changed since round 8 |

What these numbers do not show:

- They are the record of how the program developed. The program changed between rounds, so the table cannot be produced again; `eval` measures today's program on all nine rounds together: 93%.
- On two other sets that a language model wrote, `eval` reports 59% (119 questions) and 67% (150). There, only the one document a question was written from counts as right, so other good answers count as wrong, but these questions are also harder.
- The program's author graded them, and about one question in ten was a judgement call.
- In rounds 8 and 9, 35 of the 60 questions resemble one from an earlier round, because the generator likes the same topics. Of the 25 others, 22 were right (88%). Round 7 shows that unusual or vague questions do worse.
- After round 9 the second look was limited to five candidates for speed. The grades of rounds 8 and 9 stayed the same.
- The descriptions were written for the documents in this demo. Your own documents only have them if you add them.

Every labelled question is in `data/eval`. Reproduce the ranking figures with `vaultsearch eval --vault demo-vault` (the demo passphrase is `demo-vault-not-for-real-data`), adding `--sweep` for the settings comparison. All of these questions have now influenced the program, so a new comparison needs new ones.

The glossary is deliberately careful. An earlier design that always followed the closest entry reached 85% on the author's questions and fell from 56% to 44% (exact source first) on independent ones. Now an entry counts only if it fits the question better than every document the user may read.

## Speed

4 virtual CPU cores with AVX-512 VNNI.

| | First version | This version |
| --- | --- | --- |
| Import the demo corpus (1,285 documents) without the included vectors | 313 s | 16 s |
| One passage of 160 tokens, one core | 645 ms | 38 ms |
| One question through the language models, one core | 62 ms | 2.5 ms |
| Complete web request, median | 28 ms | 12 to 17 ms depending on the load of the machine; most of it is the second look |
| Memory of the running demo | 285 MB | 158 MB |

CPUs with AVX2 but without VNNI take about twice as long per passage. Adding one document to a vault of 16,000 takes 1.6 seconds, most of it for unlocking, loading and saving the vault. Only new and changed documents are processed.

Search alone, without the second look, on synthetic documents of which the user may read half:

| Documents | 1 thread, median | 4 threads, median | 4 threads, 99th percentile |
| --- | --- | --- | --- |
| 10,000 | 0.6 ms | 0.5 ms | 0.7 ms |
| 50,000 | 1.9 ms | 1.0 ms | 1.3 ms |
| 200,000 | 18.6 ms | 2.9 ms | 5.4 ms |

A question that uses the glossary scans the vectors a second time. With 200,000 documents, throughput went from 59 queries per second with one user to 432 with four simultaneous users. Gains above the thread count come from cache effects, so expect other machines to differ.

### A large vault on a laptop

The running web server with 57,600 real documents (the FiQA collection, 97,814 passages, 21 access rules), measured over HTTP on a laptop with an AMD Ryzen 5 5500U, which has 6 cores and AVX2 but no VNNI. 200 questions for each person:

| | |
| --- | --- |
| Import of 1,200 more documents, all vectors computed | 50 s |
| Start of the server | 3.8 s |
| Memory while running, and at most while loading | 720 MB, 1.5 GB |
| One search, median and 95th percentile | 71 and 89 ms for someone who may read everything, 63 and 80 ms for someone who may read 5% |
| Eight people at once | 31 searches a second, half of them within 0.25 s |
| Adding one document | 5.7 s. A running server notices within a second and reads the vault again, which takes 3.3 s; who searches just then waits for it |

The index is not what takes the time: keywords and vectors together need 4 to 7 ms. The rest is the language models, above all the second look, which costs about 0.1 s of processor time however large the vault is.

What does grow with the vault is the cost of a change, because the whole index file is written anew. For many small changes, collect them into one import.

This measurement also found a mistake. The language models asked the system for their working memory anew at every step, which cost little in a small process and as much as the work itself in one that holds a large vault. Before each thread kept its memory, a search took 119 ms instead of 71, and the 1,200 documents 88 s instead of 50. The first import of all documents took 52 minutes with that older version and was not repeated.

Run `vaultsearch bench` on your own machine; the figures above are in [benchmark.json](benchmark.json).

What many access rules cost, from 2 to 100,000, is measured in [access-rules.md](access-rules.md). How well the desktop program names an answer, or admits that there is none,
is in [answers.md](answers.md).
