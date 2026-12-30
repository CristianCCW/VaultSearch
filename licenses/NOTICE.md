# Third-party material

The MIT License in the main folder covers VaultSearch's own work only. The material below keeps its own terms.

| Component | Version | Licence | Where |
| --- | --- | --- | --- |
| mdbr-leaf-ir weights and vocabulary (MongoDB), rounded to 8 bits, output cut to 512 numbers | 2025 | Apache-2.0 | `models/leaf-ir.vsm` |
| mdbr-leaf-mt weights and vocabulary (MongoDB), rounded to 8 bits, output cut to 512 numbers | 2025 | Apache-2.0 | `models/leaf-mt.vsm` |
| ms-marco-MiniLM-L6-v2 weights and vocabulary (cross-encoder), rounded to 8 bits | 2021 | Apache-2.0 | `models/second-look.pair` |
| minilm-uncased-squad2 weights and vocabulary (deepset, trained on SQuAD 2.0), rounded to 8 bits; the base model is MiniLM (Microsoft, MIT) | 2020 | CC BY 4.0, <https://creativecommons.org/licenses/by/4.0/> | `models/answer.span` |
| Monocypher | 4.0.2 | BSD-2-Clause or CC0-1.0 | `third_party/monocypher` |
| JSON for Modern C++ | 3.11.3 | MIT | `third_party/json` |
| cpp-httplib | 0.72.0 | MIT | `third_party/httplib` |
| doctest | 2.4.11 | MIT | `third_party/doctest` |
| NIST SP 800-53, SP 800-171, SP 800-218 and CSF 2.0 (OSCAL editions, reformatted) | see each document's source field | Public domain | `data/nist` |

The plain descriptions (`summary` fields, `data/nist/summaries.txt`) were written for this project and are not NIST text.
The benchmarks fetched by `tools/fetch_beir.py` are not included; they have their own licences.
`src/pdf_tables.inc` lists glyph names and encodings from the PDF standard and the Adobe Glyph List
(terms in `Adobe-Glyph-List.txt`), taken from pdfminer.six (MIT).
`src/unicode_tables.inc` is derived from the Unicode Character Database 15.1 (terms in `Unicode-3.0.txt`).

The packages of the Release workflow for Windows are built with Microsoft Visual C++ and contain parts of its runtime library,
which Microsoft allows to distribute as part of a program.

A desktop package made with `tools/direct.py` is built with MinGW-w64 GCC and contains parts of its runtime:

| Component | Licence | Text |
| --- | --- | --- |
| libstdc++ and libgcc | GPL-3.0 with the GCC Runtime Library Exception, which permits this use under any terms | `runtime/GCC-runtime-exception.txt`, `runtime/GPL-3.0.txt` |
| MinGW-w64 runtime | mixed permissive and public domain | `runtime/mingw-w64-runtime.txt` |
| winpthreads | MIT and BSD-3-Clause | `runtime/winpthreads.txt` |

`docs/demo/vaultsearch.js` and `.wasm`, the demo inside a web page, are built with Emscripten and contain parts of its runtime:

| Component | Licence | Text |
| --- | --- | --- |
| Emscripten | MIT or University of Illinois/NCSA | `runtime/Emscripten.txt` |
| musl | MIT | `runtime/musl.txt` |
| LLVM libc++, libc++abi, libunwind and compiler-rt | Apache-2.0 with LLVM exceptions | `runtime/LLVM.txt` |

The packages need no separately installed redistributable. The models carry the licence that their publishers state. What they were
trained on, for example the MS MARCO collection, has terms of its own, which this project has not had reviewed.

NIST does not endorse this project. The Apache-2.0 and MIT texts are in `Apache-2.0.txt` and `MIT.txt`; the libraries' own licences lie in the `third_party` folders, also in the packages.
The records in `data/internal` are invented for this demonstration. Any resemblance to real
people or companies is coincidental.
