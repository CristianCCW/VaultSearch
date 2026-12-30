# How it works

```mermaid
flowchart LR
  F["PDF, Office files, web pages, text, JSONL"] --> X[Text extraction] --> P[Passages]
  P --> E[Two language models] --> V
  P --> K[Word analysis] --> V
  V[("Encrypted vault: one index per access rule")] --> A
  Q[Question] --> S["Sign-in and policy"] --> A["Only the parts this person may read"]
  A --> B["BM25 + vector scan"] --> L[Second look] --> R[Answer]
  L --> G[Audit log] --> R
```

| Part | How it works | Code |
| --- | --- | --- |
| File reading | PDF (objects, compressed streams, fonts, page layout), Word, Excel, PowerPoint, CSV and HTML, including the decompression. Each row of a table is written with the names of its columns, so that a passage makes sense without the rest. Damaged, encrypted and scanned files are skipped with a reason | `pdf.cpp`, `office.cpp`, `extract.cpp` |
| Keyword search | Inverted index with BM25, Porter stemming, and identifiers such as `AC-2(1)` kept whole | `text.cpp`, `index.cpp` |
| Meaning search | Two compact language models, leaf-ir and leaf-mt, averaged. Tokenizer and transformer are implemented from scratch and calculate with whole numbers (AVX-512, AVX2, ARM NEON, WebAssembly or portable code, with identical matrix products). An 8-bit scan rules out documents that provably cannot reach the results, and the rest are compared exactly | `embedder.cpp`, `simd.cpp` |
| Everyday wording | A glossary links the way people talk to the terms documents use: "our files are locked and they want money" also looks for ransomware. It is a plain text file you can extend with your own jargon, without importing anything again | `glossary.cpp`, `models/glossary.txt` |
| Plain descriptions | A document can carry one sentence that says in everyday words what it is about. It is searched by meaning like the text and shown with the result. 591 of the demo documents have one | `summary` field, `index.cpp` |
| Hybrid ranking | 0.9 × similarity of meaning + 0.1 × share of the best possible BM25 score; a document whose title carries the identifier you typed comes first, a rare number such as "137 million" counts extra, and so does a document that contains every word of a name typed alone (up to three words). In a long document, the passage shown is chosen by meaning and by the words of the query, because language models know little about rare names | `engine.cpp` |
| Second look | A third small model reads the question together with each of the best five candidates, if they are close, and can move them by up to 0.1 | `embedder.cpp`, `models/second-look.pair` |
| Finding the answer | In the desktop program, a fourth small model reads the best five passages, marks the words that answer the question, or reports that there are none ([test](answers.md)) | `embedder.cpp`, `models/answer.span` |
| Permissions | Classification level, allowed roles (with inheritance) and denied roles | `policy.cpp` |
| Storage | XChaCha20-Poly1305 files, Argon2id passphrase | `vault.cpp`, `crypto.cpp` |
| Audit log | Encrypted, chained records; an answer is released only after its record is on disk | `audit.cpp` |
| Web app and API | Loopback only | `server.cpp`, `web/` |
| AI assistants | [Two tools](assistants.md) over the Model Context Protocol, for one person at a time, through the same search | `mcp.cpp` |

The corpus is 1,236 entries from NIST SP 800-53, SP 800-171, SP 800-218 and the Cybersecurity Framework 2.0, plus 49 invented records from a fictional company.

## The demo inside a web page

[The page](https://cristianccw.github.io/VaultSearch/demo/) runs this program, not an imitation. `python tools/browser_demo.py` compiles the same sources with [Emscripten](https://emscripten.org) to 1.5 MB of WebAssembly. The page fetches models and documents from this repository, checks their SHA-256, and the program builds the encrypted vault in memory. Requests of the unchanged web app go to the program's own HTTP server in a background thread of the page instead of a network, so sign-in, access rights and the audit log are the real ones. Only password hashing is faster there, because the demo's password is public anyway.

With one thread a search takes about a quarter of a second. On 567 questions the first result was the native program's in 562. The others differ because the last digits of the models' arithmetic depend on the processor. `node tools/check_demo.mjs` tests the compiled program, and the search and security tests of this repository, the comparison with an index without the hidden documents included, passed when they were compiled the same way.

## Tests

```sh
ctest --test-dir build --output-on-failure        # add -C Release on Windows
```

140 test cases in thirteen groups cover the ranking maths, reading files (including damaged and hostile ones), agreement of all four models with an independent reference, identical arithmetic on every CPU path, the glossary, the access rules, non-interference of hidden documents, tampering with every file, the web API over real HTTP, the protocol for AI assistants, and concurrency. They run 86% of the program's lines, or 94% without the measuring commands `eval` and `bench`. Most of what is left are Windows dialogs, vector instructions that the measuring laptop lacks, and answers to a full disk or too little memory. Sanitizer builds: `-DVS_SANITIZE=address,undefined` or `-DVS_SANITIZE=thread`. For fuzzing, configure with Clang and `-DVS_FUZZ=ON`, then build only that target: `cmake --build build --target fuzz_parsers`. In version 1.1 the parsers took 350,000 generated inputs with the address and undefined-behaviour checkers and a million more without them, and the PDF reader the 1,136 deliberately difficult files of the pdf.js project, without a crash or a hang.
