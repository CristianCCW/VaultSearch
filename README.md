# VaultSearch

[![CI](https://github.com/CristianCCW/VaultSearch/actions/workflows/ci.yml/badge.svg)](https://github.com/CristianCCW/VaultSearch/actions/workflows/ci.yml)
[![macOS](https://github.com/CristianCCW/VaultSearch/actions/workflows/macos.yml/badge.svg)](https://github.com/CristianCCW/VaultSearch/actions/workflows/macos.yml)
[![Quality](https://github.com/CristianCCW/VaultSearch/actions/workflows/quality.yml/badge.svg)](https://github.com/CristianCCW/VaultSearch/actions/workflows/quality.yml)

**Search that hides a forbidden document can still tell you what is in it.** With one shared index, the order of the visible results is enough to find out which words hidden documents contain, and how many of them. [Try the attack in your browser.](https://cristianccw.github.io/VaultSearch/)

VaultSearch is a document search in C++20 where that does not work. It ranks by meaning and by keywords, runs offline in one process, and gives every person exactly the results they would get if the documents hidden from them did not exist.

[![The demo asks one question for a contractor and an executive. Below each list it says what a usual search would have changed](docs/images/same-question.png)](https://cristianccw.github.io/VaultSearch/demo/)

## What was measured

| | Usual design: one index, filtered afterwards | VaultSearch |
| --- | ---: | ---: |
| Answers whose scores or documents hidden files changed | 5,242 of 5,278 | **0** |
| Answers with other documents or another order | 806 of 5,278 | **0** |
| Searching for a word in 1,000 hidden documents takes longer than for a word in none | 93% of the time | 51% (chance: 50%) |
| One search, 100,000 documents, 1,000 access rules, person who may read half | 7.6 ms | **4.1 ms** |

- **The attack works, but not here.** Against SQLite FTS5 with results filtered afterwards, a reader who sees only the order named all 575 tested words of hidden documents, without a false alarm on 300 others. [The same attack](tools/leak_attack.py) is a test of this engine and learns nothing.
- **It finds things.** Better than BM25 on all three public benchmarks it was tried on, none of them used for tuning: nDCG@10 +7% on SciFact, +17% on NFCorpus, +54% on FiQA. With three models of 23 million parameters it is [about level with one of 109 million](docs/evaluation.md#next-to-well-known-models), bge-base-en-v1.5.
- **It scales in access rules.** Separate statistics are free up to 1,000 rules and [still fast at 10,000](docs/access-rules.md). The price is memory for words, about three times as much.
- **It can be checked.** The same comparison as a tool for other search engines, [permleak](https://github.com/CristianCCW/permleak), shows [which of ten leak](https://github.com/CristianCCW/permleak/blob/main/RESULTS.md) and what stopped it in each. The weakness has been known [since 2005](https://www.usenix.org/conference/fast-05/security-model-full-text-file-system-search-multi-user-environments).

[All results, how to repeat them, and what they do not show](docs/evaluation.md)

## Try it

**[Run it in your browser](https://cristianccw.github.io/VaultSearch/demo/).** The whole program, compiled to WebAssembly. Nothing to install; it loads 80 MB, mostly language models.

Or [download the latest release](https://github.com/CristianCCW/VaultSearch/releases/latest) for Windows or Linux, unpack it and open `Start demo.bat`, or run `./vaultsearch demo --open`. The programs are not code-signed, so Windows may warn you. The Linux one needs glibc 2.35 or newer.

Or build it, with CMake 3.20 and Visual Studio 2022, GCC 12 or Clang 16 (or newer). The clone is about 105 MB, mostly language models. Macs and ARM processors are new in this version: there is no ready program for them yet, so build it.

```sh
cmake -S . -B build
cmake --build build --config Release --parallel
./build/vaultsearch demo --open                  # Windows: .\build\Release\vaultsearch.exe demo --open
```

The browser opens with 1,285 documents of an invented company and seven people to sign in as. Start with **Compare two people side by side**, then try:

| Question | Who sees something special |
| --- | --- |
| Are we buying another company? | Victoria (executive) |
| How much does a senior developer earn? | Omar (HR), Victoria |
| Someone pretended to be a vendor to steal money | Priya (finance), Maya (security) |
| Known holes in our systems that are not patched yet | Maya only |

## For AI assistants

An assistant that answers from company documents has the same problem, and it can ask thousands of questions. Give each person a token, and their assistant finds what they may read, with the same guarantee, over the [Model Context Protocol](https://modelcontextprotocol.io):

```sh
vaultsearch user token maya.chen --vault demo-vault       # while the demo runs; passphrase: demo-vault-not-for-real-data
claude mcp add --transport http vaultsearch http://localhost:8080/mcp --header "Authorization: Bearer vst_..."
```

[Other assistants, your own programs, and what this does not protect](docs/assistants.md)

## How documents stay hidden

Many systems rank everything first and remove forbidden results afterwards. But BM25 gives rare words more weight, and to know how rare a word is, it counts the hidden documents too.

VaultSearch keeps a small index for each access rule. A question only reaches the parts its user may read, and word counts, document counts and lengths are added up over those alone. The tests compare every demo user, and random access rules, with an index that never contained the hidden documents, and require identical bits.

Around that: parsers for PDF, Word, Excel, PowerPoint and web pages, tokenizer and transformer inference written for this project, an encrypted vault, users and roles, and an audit log.

| Read more | |
| --- | --- |
| [How it works](docs/how-it-works.md) | The parts, where their code is, and the tests |
| [Your own documents](docs/using.md) | Set up a vault with people and roles, import, serve |
| [AI assistants](docs/assistants.md) | Search with one person's rights, over the Model Context Protocol |
| [Security design](docs/SECURITY.md) | What is protected from whom, and known limits |
| [Measured results](docs/evaluation.md) | Leaks, search quality, speed |

## For one person: VaultSearch Desktop

The same engine as a Windows program for a folder of your own files, without console or account. It marks the words that answer your question, names the page, slide or sheet, shows when versions of a file disagree, and compares each passage with the original on disk. When no passage has the answer it usually says so: on 500 trick questions without one, wrong "strong matches" fell from 405 to 95. [Guide](DESKTOP.md) · [Test](docs/answers.md) · [Every measured failure](docs/personal-reliability.md)

## Limits

- English only. Scanned PDFs need text recognition first.
- The whole index is in memory and vector search is exact, which suits up to a few hundred thousand passages. With 98,000 on a laptop, [a search takes 0.07 seconds and adding one document 6](docs/evaluation.md#a-large-vault-on-a-laptop).
- A demonstration project without an independent security audit. Built with AI assistance (Claude, OpenAI Codex), as the commits say.

**Contact:** [open an issue](https://github.com/CristianCCW/VaultSearch/issues/new), about a mistake you found, a question or work. Issues are public.

VaultSearch's own code, documentation and invented records are under the [MIT License](LICENSE). The bundled language models, libraries and NIST texts [keep their own terms](licenses/NOTICE.md).
