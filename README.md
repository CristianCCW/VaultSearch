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
| Meaning search | Two compact language models, leaf-ir and leaf-mt, averaged. Tokenizer and transformer are implemented from scratch and calculate with whole numbers (AVX-512, AVX2 or portable code, with identical matrix products). An 8-bit scan rules out documents that provably cannot reach the results, and the rest are compared exactly | `embedder.cpp`, `simd.cpp` |
| Everyday wording | A glossary links the way people talk to the terms documents use: "our files are locked and they want money" also looks for ransomware. It is a plain text file you can extend with your own jargon, without importing anything again | `glossary.cpp`, `models/glossary.txt` |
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

515 questions, searched with an identity that may read everything. The fairest test is the last set: 119 questions that another language model (Qwen3 4B) wrote from randomly chosen documents, in the words of someone who does not know the official terms. No part of VaultSearch was tuned on them. The same model then judged whether the first result answers the question.

| 119 unseen questions | First result answers it (AI judge) | First result is the exact source document | Source in the first 10 |
| --- | --- | --- | --- |
| Keyword only | 72% | 25% | 51% |
| Previous version | 87% | 38% | 82% |
| This version, without the glossary | 87% | 41% | 77% |
| **This version** | **91%** | **41%** | **76%** |

The judge is generous, and the exact-source column is strict, because several NIST documents often answer the same question. The truth lies between them. The four points between the versions are five questions, which could be chance. What is certain is that the new, much faster models did not make results worse at the top, while the source document drops out of the first ten slightly more often.

On hand-labelled questions, a correct document comes first for 84% of the 86 everyday ones (62% before) and 83% to 85% of the three older sets outside development. Exact identifiers are always found. The same person wrote those everyday questions and the glossary, so that gain is optimistic: it shows what happens when the glossary knows an expression.

That is also why the glossary is careful. An earlier design that always followed the closest entry reached 85% on the author's questions and fell from 56% to 44% (exact source first) on independent ones. Now an entry counts only if it fits the question better than every document the user may read.

Six combinations of four models were compared on 269 AI-written questions. The larger models that this version replaced score the same within a few questions.

Reproduce the exact-source and hand-labelled figures with `vaultsearch eval --vault demo-vault` (the demo passphrase is `demo-vault-not-for-real-data`), adding `--sweep` for the settings comparison.

### Speed

4 virtual CPU cores with AVX-512 VNNI.

| | Previous version | This version |
| --- | --- | --- |
| Import the demo corpus (1,285 documents) without the included vectors | 313 s | 14 s |
| One passage of 160 tokens, one core | 645 ms | 38 ms |
| One question through the language models, one core | 62 ms | 2.5 ms |
| Complete web request, median | 28 ms | 7 ms |
| Memory of the running demo | 285 MB | 130 MB |

CPUs with AVX2 but without VNNI take about twice as long per passage. Adding one document to a vault of 11,000 takes 1.2 seconds, most of it for unlocking, loading and saving the vault. Only new and changed documents are processed.

Search alone, on synthetic documents of which the user may read half:

| Documents | 1 thread, median | 4 threads, median | 4 threads, 99th percentile |
| --- | --- | --- | --- |
| 10,000 | 0.6 ms | 0.5 ms | 0.7 ms |
| 50,000 | 1.9 ms | 1.0 ms | 1.3 ms |
| 200,000 | 18.6 ms | 2.9 ms | 5.4 ms |

A question that uses the glossary scans the vectors a second time. With 200,000 documents, throughput went from 59 queries per second with one user to 432 with four simultaneous users. Gains above the thread count come from cache effects, so expect other machines to differ.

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

To teach it your organisation's own expressions, add lines to `models/glossary.txt`, such as `Project Atlas; sensor platform | the green box; that thing in the warehouse`. The glossary is not encrypted and works for everyone, so keep secrets out of it.

## Tests

```sh
ctest --test-dir build --output-on-failure        # add -C Release on Windows
```

65 test cases in nine groups cover the ranking maths, agreement of both models with an independent reference, identical arithmetic on every CPU path, the glossary, the access rules, non-interference of hidden documents, tampering with every file, the web API over real HTTP, and concurrency. Sanitizer builds: `-DVS_SANITIZE=address,undefined` or `-DVS_SANITIZE=thread`. For fuzzing, configure with Clang and `-DVS_FUZZ=ON`, then build only that target: `cmake --build build --target fuzz_parsers`.

## Limits

- English only: the model and stemmer are built for English.
- Input is plain text, Markdown or JSONL. Convert PDF and Word files first.
- The whole index is held in memory and vector search is exact, which suits up to a few hundred thousand passages.
- This is a demonstration project and has not had an independent security audit.

Licences of the bundled models, libraries and data are in [licenses/NOTICE.md](licenses/NOTICE.md).
