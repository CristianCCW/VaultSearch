# VaultSearch | Offline document search in C++20

[![CI](https://github.com/CristianCCW/VaultSearch/actions/workflows/ci.yml/badge.svg)](https://github.com/CristianCCW/VaultSearch/actions/workflows/ci.yml)
[![Quality](https://github.com/CristianCCW/VaultSearch/actions/workflows/quality.yml/badge.svg)](https://github.com/CristianCCW/VaultSearch/actions/workflows/quality.yml)

**Search that hides a forbidden document can still tell you what is in it.** With one shared index, the order of the visible results is enough to find out which words hidden documents contain, and how many of them. [Try the attack in your browser](https://cristianccw.github.io/VaultSearch/), then see how this engine stops it.

VaultSearch combines BM25 keyword ranking with transformer embeddings to search local documents. It keeps indexes separate by permission so restricted files cannot skew the ranking of visible results.

**C++20 · CMake · Linux and Windows · GitHub Actions**

![The same question asked by an executive and by a contractor](docs/images/same-question.png)

In the demo, an executive searching for “are we buying another company?” sees a confidential acquisition memo. A contractor asking the same question sees only public documents. The search and language models run locally in one process.

## Evaluation

- **Ranking quality.** Hybrid retrieval improved nDCG@10 over BM25 by 8% on SciFact, 17% on NFCorpus and 54% on FiQA. These benchmarks were held out of tuning.
- **Access control.** Across 754 queries and seven user profiles, restricted files changed the returned documents or their order in **0 of 5,278 cases** with separate indexes and **806 cases** with post-filtering. Counting score-only changes raised the post-filtering total to 5,242.
- **The attack, reproduced.** Against SQLite FTS5 with results filtered afterwards, a reader who sees only the order of results named all 575 tested words of hidden documents and the exact number of documents for each, with no false alarm on 300 others. The same attack is a test of this engine and learns nothing. [Script](tools/leak_attack.py). To check a search of your own, use [permleak](https://github.com/CristianCCW/permleak). It also shows [which of ten search engines leak](https://github.com/CristianCCW/permleak/blob/main/RESULTS.md) and what stopped it in each. The weakness itself has been known [since 2005](https://www.usenix.org/conference/fast-05/security-model-full-text-file-system-search-multi-user-environments).
- **Reads real files.** PDF, Word, web pages and text, with parsers written for this project.
- **Can be checked.** The main numbers come from commands in this repository. GitHub repeats the SciFact, NFCorpus and hidden-document measurements on every push.

## Try it

**[Download the latest release](https://github.com/CristianCCW/VaultSearch/releases/latest)** for Windows or Linux. `VaultSearch-Desktop` is the Windows program for your own files. The others are the demo: unpack one and open `Start demo.bat`, or run `./vaultsearch demo --open`. The programs are not code-signed, so Windows may warn you. The Linux one needs glibc 2.35 or newer, as in Ubuntu 22.04 and Debian 12. Packages of every change are at the end of each run of the [Release workflow](https://github.com/CristianCCW/VaultSearch/actions/workflows/release.yml).

To build it yourself, clone the repository (about 105 MB, most of it the language models). You need CMake 3.20 or newer and a C++20 compiler (Visual Studio 2022, GCC 12+ or Clang 16+).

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

In the commands below, `vaultsearch` stands for the program you just built or unpacked: `./build/vaultsearch`, `.\build\Release\vaultsearch.exe`, or `./vaultsearch` in a package.

To see your own files in the demo, leave it running and import some in a second window. They can be found at once:

```sh
vaultsearch import ./my-folder --vault demo-vault --level INTERNAL --roles employee    # passphrase: demo-vault-not-for-real-data
```

## For one person: VaultSearch Desktop

The same engine as a Windows program for a folder of your own files. No console, no account, an encrypted index, and a button that checks each passage against the original on disk. It marks the words that answer your question and says when there are none: on 500 trick questions without an answer, false matches fell from 405 to 93. [Guide](DESKTOP.md), [test](docs/answers.md) and [every measured failure](docs/personal-reliability.md).

## What is inside

```mermaid
flowchart LR
  F["PDF, Word, web pages, text, JSONL"] --> X[Text extraction] --> P[Passages]
  P --> E[Two language models] --> V
  P --> K[Word analysis] --> V
  V[("Encrypted vault: one index per access rule")] --> A
  Q[Question] --> S["Sign-in and policy"] --> A["Only the parts this person may read"]
  A --> B["BM25 + vector scan"] --> L[Second look] --> R[Answer]
  L --> G[Audit log] --> R
```

| Part | How it works | Code |
| --- | --- | --- |
| File reading | PDF (objects, compressed streams, fonts, page layout), Word and HTML, including the decompression. Damaged, encrypted and scanned files are skipped with a reason | `pdf.cpp`, `extract.cpp` |
| Keyword search | Inverted index with BM25, Porter stemming, and identifiers such as `AC-2(1)` kept whole | `text.cpp`, `index.cpp` |
| Meaning search | Two compact language models, leaf-ir and leaf-mt, averaged. Tokenizer and transformer are implemented from scratch and calculate with whole numbers (AVX-512, AVX2 or portable code, with identical matrix products). An 8-bit scan rules out documents that provably cannot reach the results, and the rest are compared exactly | `embedder.cpp`, `simd.cpp` |
| Everyday wording | A glossary links the way people talk to the terms documents use: "our files are locked and they want money" also looks for ransomware. It is a plain text file you can extend with your own jargon, without importing anything again | `glossary.cpp`, `models/glossary.txt` |
| Plain descriptions | A document can carry one sentence that says in everyday words what it is about. It is searched by meaning like the text and shown with the result. 591 of the demo documents have one | `summary` field, `index.cpp` |
| Hybrid ranking | 0.9 × similarity of meaning + 0.1 × share of the best possible BM25 score; a document whose title carries the identifier you typed comes first, and a rare number such as "137 million" counts extra | `engine.cpp` |
| Second look | A third small model reads the question together with each of the best five candidates, if they are close, and can move them by up to 0.1 | `embedder.cpp`, `models/second-look.pair` |
| Finding the answer | In the desktop program, a fourth small model reads the best five passages, marks the words that answer the question, or reports that there are none ([test](docs/answers.md)) | `embedder.cpp`, `models/answer.span` |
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

### Search quality on public benchmarks

[BEIR](https://github.com/beir-cellar/beir) collects search tests whose relevance judgements were made by people unconnected to this project. Three sets were chosen before measuring, small enough for a laptop and with questions or claims as queries; none was used to set anything in VaultSearch, and all three are reported. nDCG@10 rewards relevant documents near the top of the first ten results (1 is perfect).

| Test set | Documents | Questions | Keywords only (BM25) | Meaning only | VaultSearch | Gain over keywords, 95% interval |
| --- | --- | --- | --- | --- | --- | --- |
| SciFact (scientific claims) | 5,183 | 300 | 0.688 | 0.738 | **0.742** | +0.026 to +0.083 |
| NFCorpus (nutrition) | 3,633 | 323 | 0.327 | 0.377 | **0.383** | +0.040 to +0.071 |
| FiQA (personal finance) | 57,638 | 648 | 0.257 | 0.385 | **0.395** | +0.117 to +0.159 |

```sh
python tools/fetch_beir.py                      # 60 MB; needs only Python
vaultsearch beir beir/scifact beir/nfcorpus beir/fiqa      # minutes for the first two, 20 to 40 for FiQA
```

- The measurements were checked with trec_eval, the standard tool: all 15 agree to within 0.002. `--runs DIR` writes the result lists for your own check.
- The language models are pre-trained by others, who may have trained on public collections such as these.
- The second look changes little here (between -0.002 and +0.004). It earns its place on everyday questions, below: without it, the first result is right for 88% instead of 93% of the questions of the nine rounds, which it was chosen on. `vaultsearch eval` prints both. The glossary, made for security topics, makes almost no difference here.

### Influence of hidden documents

`vaultsearch leaks` (3 to 7 minutes) asks all 754 demo questions as each of the seven demo people and compares every answer with that of an index which never contained the documents hidden from that person.

| | One index, results filtered afterwards | VaultSearch |
| --- | --- | --- |
| Answers whose scores or documents differ | 5,242 of 5,278 | **0 of 5,278** |
| Answers with other documents or another order | 806 of 5,278 | **0 of 5,278** |

Only 17 to 39 of the 1,285 documents are hidden, depending on the person. They still shift nearly every score, because word statistics and document counts include them. The comparison uses the same ranking and filters the best 100 results.

#### The demo's own questions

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

### Speed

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

Run `vaultsearch bench` on your own machine; the figures above are in `docs/benchmark.json`.

## Your own documents

```sh
vaultsearch init                                          # asks for a passphrase of at least 15 characters
vaultsearch role add staff
vaultsearch role add contractor
vaultsearch role add legal --includes staff
vaultsearch user add jane --clearance CONFIDENTIAL --roles legal          # asks for a password, also 15 or more
vaultsearch user add sam --clearance INTERNAL --roles auditor               # may read the audit log
vaultsearch import ./contracts --level CONFIDENTIAL --roles legal   # PDF, .docx, .html, .txt and .md
vaultsearch ingest records.jsonl
vaultsearch serve
```

A file that cannot be read does not stop an import: it is listed with the reason, for example that it is a scan or protected. Importing a folder again only processes what changed. Documents are stored in parts of 2,000, so an interrupted import continues where it stopped, and a long one does not hold up changes to users and rights. If someone removes or changes a document while an import is replacing it, their change stands and the import lists the document. A document's id is the folder's name and the path in it, such as `contracts/2026/lease.pdf`, of at most 1,024 bytes. Files that were deleted from the folder stay in the vault until you `remove` them.

Each line of a `.jsonl` file is one document. The access fields are required, and a misspelled field or role stops the import:

```json
{"id": "HR-7", "title": "Leave policy", "text": "...", "classification": "INTERNAL", "roles": ["staff"], "deny_roles": ["contractor"],
 "summary": "How many days off you get and how to ask for them."}
```

The optional `summary` (up to 500 characters) is worth writing for documents full of official language: it improved everyday questions more than any other change. Put each document on one line; the example is wrapped to be readable.

A role of `"*"` means every signed-in user. Changes to users, roles and documents apply to a running server immediately. Run `vaultsearch --help` for everything else.

To back up a vault, copy its folder while no change is being made. If you restore an older copy, VaultSearch refuses it, because that is also what an attacker would do to bring back old rights. Run `vaultsearch audit accept-restore` to confirm that it was you.

To teach it your organisation's own expressions, add lines to `models/glossary.txt`, such as `Project Atlas; sensor platform | the green box; that thing in the warehouse`. The glossary is not encrypted and works for everyone, so keep secrets out of it.

## Tests

```sh
ctest --test-dir build --output-on-failure        # add -C Release on Windows
```

121 test cases in twelve groups cover the ranking maths, reading files (including damaged and hostile ones), agreement of all four models with an independent reference, identical arithmetic on every CPU path, the glossary, the access rules, non-interference of hidden documents, tampering with every file, the web API over real HTTP, and concurrency. Before the desktop part was added they ran about 87% of the program's lines, or 94% without the two measuring commands `eval` and `bench`; it has not been measured since. Sanitizer builds: `-DVS_SANITIZE=address,undefined` or `-DVS_SANITIZE=thread`. For fuzzing, configure with Clang and `-DVS_FUZZ=ON`, then build only that target: `cmake --build build --target fuzz_parsers`. In version 1.1 the parsers took 350,000 generated inputs with the address and undefined-behaviour checkers and a million more without them, and the PDF reader the 1,136 deliberately difficult files of the pdf.js project, without a crash or a hang.

## Limits

- English only: the model and stemmer are built for English.
- PDF files must contain text: scans need text recognition first. PDFs with a password, or with fonts that do not say what their symbols mean, are refused. Tables and columns are read in the order of the file, and Word headers, footnotes and comments are left out.
- The whole index is held in memory and vector search is exact, which suits up to a few hundred thousand passages.
- This is a demonstration project and has not had an independent security audit.

## License

VaultSearch's own code, documentation and invented demo records are under the [MIT License](LICENSE). It does not cover the bundled language models, third-party libraries and NIST text, which keep their own terms, listed in [licenses/NOTICE.md](licenses/NOTICE.md).
