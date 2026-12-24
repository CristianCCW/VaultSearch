# VaultSearch

An offline search engine, written in C++20, that understands what a question means and only ever answers from documents the person asking is allowed to read.

Ask "are we buying another company?" as an executive and the first answer is the confidential acquisition memo, although it shares almost no words with the question. Ask the same as a contractor and you get public material, with nothing to suggest that the memo exists.

Everything runs on one machine in one program: no Python, no model server, no network calls.

## Try it

You need CMake 3.20 or newer and a C++20 compiler (Visual Studio 2022, GCC 12+ or Clang 16+).

**Windows** (in "Developer PowerShell for VS 2022")

```powershell
cmake -S . -B build
cmake --build build --config Release
.\build\Release\vaultsearch.exe demo --open
```

**Linux**

```sh
cmake -S . -B build
cmake --build build --parallel
./build/vaultsearch demo --open
```

Your browser opens at http://localhost:8080. Sign in as any of the listed people. The demo starts in a few seconds, because the vectors for its 1,285 documents are included.

Good questions to compare between people:

| Question | Who sees something special |
| --- | --- |
| Are we buying another company? | Victoria (executive) |
| How much does a senior developer earn? | Omar (HR), Victoria |
| Someone pretended to be a vendor to steal money | Priya (finance), Maya (security) |
| Known holes in our systems that are not patched yet | Maya only |
| Can I put customer information into ChatGPT? | Everyone |

Sign in as Alex (auditor) to read the audit log of all of it.

## What is inside

| Part | How it works | Code |
| --- | --- | --- |
| Keyword search | Inverted index with BM25, Porter stemming, and identifiers such as `AC-2(1)` kept whole | `text.cpp`, `index.cpp` |
| Meaning search | Two language models, gte-base and snowflake-arctic-embed-m, averaged. Tokenizer and transformer are implemented from scratch with 8-bit weights (AVX-512, AVX2 or portable code). An 8-bit scan rules out documents that provably cannot reach the results, and the rest are compared exactly | `embedder.cpp`, `simd.cpp` |
| Hybrid ranking | 0.9 × similarity of meaning + 0.1 × share of the best possible BM25 score; a document whose title carries the identifier you typed comes first | `engine.cpp` |
| Permissions | Classification level, allowed roles (with inheritance) and denied roles | `policy.cpp` |
| Storage | XChaCha20-Poly1305 files, Argon2id passphrase | `vault.cpp`, `crypto.cpp` |
| Audit log | Encrypted, chained records; an answer is released only after its record is on disk | `audit.cpp` |
| Web app and API | Loopback only | `server.cpp`, `web/` |

The corpus is 1,236 entries from NIST SP 800-53, SP 800-171, SP 800-218 and the Cybersecurity Framework 2.0, plus 49 invented records from a fictional company.

## How documents stay hidden

Many search systems find the best matches first and remove forbidden ones afterwards. That leaks: result counts shrink, and word statistics computed over all documents shift the scores of the visible ones.

VaultSearch splits the index by access rule. Each distinct rule has its own inverted index and vectors, and a query is only given the parts its user may read. Term frequencies, document counts and average lengths come from those parts alone. So the results are **bit-for-bit the same as if the hidden documents did not exist**, and the tests check exactly that, for every demo user and for random access rules.

Read [docs/SECURITY.md](docs/SECURITY.md) for the threat model and its limits.

## Measured results

### Search quality

246 questions with hand-labelled answers, searched with an identity that may read everything. The most demanding test is a set of 86 questions in everyday words only, such as "a big red button that cuts the electricity". They were written before any of the models below had seen them:

| 86 everyday questions | nDCG@10 | MRR | Recall@10 | First result correct |
| --- | --- | --- | --- | --- |
| Keyword only | 0.236 | 0.327 | 0.268 | 23% |
| Meaning only | 0.599 | 0.702 | 0.651 | 62% |
| **Hybrid** | **0.589** | **0.703** | **0.641** | **62%** |

The previous version, with two small models (MiniLM and Arctic XS), scored 0.489 nDCG on the same questions and put a correct document first for 49%. Over all four question sets outside the development group, exact identifiers are found every time, and everyday wording gets a correct first result in 69% of cases.

How the models were chosen: fifteen approaches were compared on 160 earlier questions, including larger single models, learned sparse expansion, token-level matching, re-ranking, relevance feedback and sentence-level vectors. The best two candidates then met the 86 new questions, with the rule for choosing between them fixed in advance. The score weights were chosen on the 36 development questions only.

One author wrote the questions, the labels and the fictional records, so read this as a comparison between methods, not a promise.

Reproduce it with `vaultsearch eval --vault demo-vault` (the demo passphrase is `demo-vault-not-for-real-data`), adding `--sweep` for the settings comparison.

### Speed

4 virtual CPU cores with AVX-512, synthetic documents, user may read half of them. Turning the question into vectors is extra: about 60 ms on one thread, less when the cores share it.

| Documents | 1 thread, median | 4 threads, median | 4 threads, 99th percentile |
| --- | --- | --- | --- |
| 10,000 | 0.7 ms | 0.6 ms | 0.9 ms |
| 50,000 | 2.5 ms | 1.1 ms | 1.5 ms |
| 200,000 | 23.8 ms | 3.6 ms | 5.6 ms |

With 200,000 documents, throughput went from 44 queries per second with one user to 190 with four simultaneous users. A complete web request on the demo corpus, including the language models and the durable audit record, took 28 ms (median). Gains above the thread count come from cache effects, so expect other machines to differ.

**Adding documents is the slow part.** Each passage of about 160 tokens takes roughly 0.65 seconds of one core, more on CPUs without AVX-512. The demo corpus of 1,285 documents took 5 minutes on four cores, which is why its vectors are included. Only new and changed documents are processed.

Run `vaultsearch bench` on your own machine; the figures above are in `docs/benchmark.json`.

## Your own documents

```sh
vaultsearch init                                          # asks for a passphrase
vaultsearch role add staff
vaultsearch role add legal --includes staff
vaultsearch user add jane --clearance CONFIDENTIAL --roles legal
vaultsearch import ./contracts --level CONFIDENTIAL --roles legal   # .txt and .md files
vaultsearch ingest records.jsonl
vaultsearch serve
```

Each line of a `.jsonl` file is one document. The access fields are required, and a misspelled field or role stops the import:

```json
{"id": "HR-7", "title": "Leave policy", "text": "...", "classification": "INTERNAL", "roles": ["staff"], "deny_roles": ["contractor"]}
```

A role of `"*"` means every signed-in user. Changes to users, roles and documents apply to a running server immediately. Run `vaultsearch --help` for everything else.

To back up a vault, copy its folder while no change is being made. If you restore an older copy, VaultSearch refuses it, because that is also what an attacker would do to bring back old rights. Run `vaultsearch audit accept-restore` to confirm that it was you.

## Tests

```sh
ctest --test-dir build --output-on-failure        # add -C Release on Windows
```

60 test cases in nine groups cover the ranking maths, agreement of both models with ONNX Runtime, the access rules, non-interference of hidden documents, tampering with every file, the web API over real HTTP, and concurrency. Sanitizer builds: `-DVS_SANITIZE=address,undefined` or `-DVS_SANITIZE=thread`. For fuzzing, configure with Clang and `-DVS_FUZZ=ON`, then build only that target: `cmake --build build --target fuzz_parsers`.

## Limits

- English only: the model and stemmer are built for English.
- Input is plain text, Markdown or JSONL. Convert PDF and Word files first.
- The whole index is held in memory and vector search is exact, which suits up to a few hundred thousand passages.
- This is a demonstration project and has not had an independent security audit.

Licences of the bundled models, libraries and data are in [licenses/NOTICE.md](licenses/NOTICE.md).
