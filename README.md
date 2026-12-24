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
| Meaning search | Two small language models, all-MiniLM-L6-v2 and snowflake-arctic-embed-xs, averaged. Tokenizer and transformer are implemented from scratch (AVX2 with a portable fallback), followed by an exact vector scan | `embedder.cpp`, `simd.cpp` |
| Hybrid ranking | 0.8 × similarity of meaning + 0.2 × share of the best possible BM25 score; a document whose title carries the identifier you typed comes first | `engine.cpp` |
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

160 questions with hand-labelled answers, searched with an identity that may read everything. The fairest test is the last 40, written after the design was frozen and run without changing anything afterwards:

| 40 blind questions | nDCG@10 | MRR | Recall@10 | First result correct |
| --- | --- | --- | --- | --- |
| Keyword only | 0.566 | 0.616 | 0.617 | 55% |
| Meaning only | 0.704 | 0.810 | 0.738 | 75% |
| **Hybrid** | **0.756** | **0.867** | **0.780** | **82.5%** |

Averaging two models was a measured choice. On the same 40 questions, the hybrid with one model alone scored 0.719 nDCG (MiniLM) and 0.688 (Arctic). Larger single models and a re-ranking model were also tried on the earlier questions, and were no better or far slower.

The other 120 questions were used along the way: 36 to choose the settings, 36 held out at first, and 48 to choose the models. Hybrid scored 0.800, 0.734 and 0.738 on them.

One author wrote the questions, the labels and the fictional records, and 40 questions is a small sample, so read this as a comparison between methods, not a promise. Plain-word questions remain the hard kind: across all questions outside the settings group, 32% of them did not get a labelled answer first.

Reproduce it with `vaultsearch eval --vault demo-vault` (the demo passphrase is `demo-vault-not-for-real-data`), adding `--sweep` for the settings comparison.

### Speed

4 virtual CPU cores with AVX2, synthetic documents, user may read half of them. Turning the question into vectors is extra: about 25 ms on one thread, less when the cores share it.

| Documents | 1 thread, median | 4 threads, median | 4 threads, 99th percentile |
| --- | --- | --- | --- |
| 10,000 | 0.9 ms | 0.7 ms | 0.8 ms |
| 50,000 | 9.1 ms | 1.7 ms | 2.3 ms |
| 200,000 | 30.6 ms | 10.2 ms | 12.9 ms |

With 200,000 documents, throughput went from 32 queries per second with one user to 122 with four simultaneous users. Using two models doubles the vector work compared with one; that is the price of the better answers above. A complete web request on the demo corpus, including the language models and the durable audit record, took 11 ms (median). Gains above the thread count come from cache effects, so expect other machines to differ.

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

## Tests

```sh
ctest --test-dir build --output-on-failure        # add -C Release on Windows
```

57 test cases in nine groups cover the ranking maths, agreement of both models with ONNX Runtime, the access rules, non-interference of hidden documents, tampering with every file, the web API over real HTTP, and concurrency. Sanitizer builds: `-DVS_SANITIZE=address,undefined` or `-DVS_SANITIZE=thread`. For fuzzing, configure with Clang and `-DVS_FUZZ=ON`, then build only that target: `cmake --build build --target fuzz_parsers`.

## Limits

- English only: the model and stemmer are built for English.
- Input is plain text, Markdown or JSONL. Convert PDF and Word files first.
- The whole index is held in memory and vector search is exact, which suits up to a few hundred thousand passages.
- This is a demonstration project and has not had an independent security audit.

Licences of the bundled models, libraries and data are in [licenses/NOTICE.md](licenses/NOTICE.md).
