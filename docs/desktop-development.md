# Developing VaultSearch Desktop

Notes for people who change the desktop program. Users need only the [guide](../DESKTOP.md).

## Build and test on Windows without CMake

With MinGW-w64 GCC 13, Python 3.12, Git Bash and Node 20, from the folder of the clone:

```powershell
python tools/direct.py                       # both programs and the tests, into build-direct
sh tools/suite.sh                            # the whole test suite, in parallel parts
python tools/gate.py                         # import, search, verify, edit, remove, over HTTP
python tools/mixed.py                        # all file types, failures, preview and cancellation
node --experimental-websocket tools/browser-gate.mjs             # the page in Edge
node --experimental-websocket tools/browser-gate.mjs --setup     # first start, passphrase, lock and quit
python tools/answers_bench.py dev            # naming answers, docs/answers.md
python tools/reliability_bench.py after      # 60 questions on 300 untidy files
python tools/scale.py 1000                   # import and search times; --kill interrupts imports
python tools/package.py                      # the zip, in build-direct/dist
```

`Start Personal.bat` starts the result with libraries inside the clone (`build-direct/personal-state`).

- All tests use invented files in new folders under `build-direct`, and random passphrases. The browser tests use Edge with a separate profile.
- `--screens` after `browser-gate.mjs` writes pictures of every screen to `build-direct/screens`.
- `python tools/mixed.py build-direct/Example-Ridge` makes an example library of 27 files, good and bad ones, to try by hand.
- `tools/picker.ps1` (the Windows folder dialog) and `python tools/shell-smoke.py` (Explorer and the default program for a file) open real windows and can leave them open.

## Where things are

| | |
| --- | --- |
| Reading files | `src/extract.cpp`, `src/office.cpp`, `src/pdf.cpp` |
| The folder: preview, refresh, verify, versions | `src/personal.cpp` |
| Naming the answer | `src/engine.cpp`, `src/embedder.cpp`, `src/evidence.cpp` |
| Page and local server | `web/`, `src/server.cpp` |

When a reader learns to get more out of a kind of file, raise its number in `readerOf` in `src/personal.cpp`. **Refresh library** then offers to read unchanged files of that kind again.

## Storage and sessions

The program keeps libraries in `%LOCALAPPDATA%\VaultSearch\libraries\<hash of the folder's path>`, the command `vaultsearch personal` in `personal-vault` under the current folder. A single-use code after the `#` of the address opens the browser session. The passphrase is sent once, in the body of a request to this computer, and is never logged. Searches and views are not logged; changes to the library are, as counts.

A refresh reads files one after another, without locking the folder. If anything changed between preview and confirmation, a new preview is needed. An import is saved in one step at the end, so an interrupted one leaves the library as it was.
