# VaultSearch Desktop (Windows, personal folder library)

Run **Start Personal.bat** after building, or **VaultSearch Desktop.exe** from the package. Choose a folder. Your browser opens and asks for a passphrase of at least 15 characters. There is no recovery. No console window is needed. **Lock** closes the library, **Quit** ends the program. It locks after 15 minutes without use and ends an hour after the last use.

What is measured, and what fails: [docs/personal-reliability.md](docs/personal-reliability.md) and [docs/personal-benchmark.md](docs/personal-benchmark.md).

## Try it

1. Select **Import folder**. Subfolders are included. Files are identified by their relative path. TXT, MD, MARKDOWN, HTML, HTM, DOCX and machine-readable PDFs use the built-in extractors. Limits are 16 MiB per file, 2 MiB extracted text per document and 64 MiB of new text per batch. Use small folders. Staging is in memory. Results in a PDF name the page. There is no OCR for scans. After an update that reads a kind of file better, **Refresh library** offers to read those files again.
2. Review **File report** for skipped files. Cancellation is cooperative between files, before saving begins. Successful documents are saved together. Failed replacements keep their last indexed copy. A subfolder that cannot be opened is listed in the report.
3. Search and choose **Verify original** to compare extracted text with the indexed copy. Verification checks bytes at that moment. Extraction may lose details. **Open original** hands a matching trusted document to the default Windows app. **Show in folder** asks Explorer to select it. External apps can use the network, run active content or store history. Do not use untrusted or concurrently modified folders.
4. After an edit, **Check original again** and **Reindex** update a single file. **Refresh library** previews the whole tree. Confirm to apply changes, or discard. A different snapshot at apply time requires a new preview. Files are read sequentially, without a filesystem lock. Missing files stay indexed even after confirmation. Reconnect an unavailable folder and refresh again.
5. **Remove from index** removes a searchable record. Originals and backups remain and no secure erasure is promised. Refresh can add it again. Renames appear as a missing path and a new path. Moving the root changes the selected library.

## What the labels mean

- **Likely answer**: these words in the first result seem to answer the question. They are marked in the passage. Check it, because about one in five questions without an answer still gets a wrong one ([test](docs/answers.md)).
- **Versions of this file differ**: two versions give different answers. Both are shown.
- **Strong match**: for keywords and yes-or-no questions. The best passage is close to what you typed. It can still be the wrong one.
- **Related, but may not answer this**: the passage is about the topic, but no answer stands out or it lacks the kind of fact you asked for, such as an amount.
- **No good match**: only the closest files are shown.
- **Similar files in this library**: other versions with their file dates. VaultSearch does not decide which one is in force.

## Storage and scope

The desktop program keeps libraries in `%LOCALAPPDATA%\VaultSearch\libraries/<folder-path-hash>`. Start Personal.bat keeps them in `build-direct/personal-state` instead, and the command `vaultsearch personal` in `personal-vault` under the current folder. A single-use code in the URL fragment opens the browser session. The passphrase is sent once in the body of a local request and is never logged. Searches and views are not logged. Library changes are, as counts. Browser history and Windows have records of their own. There has been no independent audit.

## Direct MinGW build and local tests

Run from the clone root in PowerShell. CMake and CTest are not invoked.

```powershell
python tools/direct.py
$env:TMP=$env:TEMP=(Resolve-Path build-direct).Path
$env:VAULTSEARCH_STATE_DIR="$env:TEMP\state"
sh tools/suite.sh   # Git Bash, the whole suite in parallel parts
python -u tools/gate.py
python tools/mixed.py
node --experimental-websocket tools/browser-gate.mjs
node --experimental-websocket tools/browser-gate.mjs --screens
node --experimental-websocket tools/browser-gate.mjs --setup --screens
python tools/reliability_bench.py after
python tools/answers_bench.py test
python tools/scale.py 1000
python tools/scale.py 300 --kill
python tools/package.py   # zip in build-direct/dist
```

This workspace already has a clean 25-file example at `build-direct/Example-Ridge`. To recreate it in a fresh clone, run `python tools/mixed.py build-direct/Example-Ridge` once and select that folder. The generator requires a new path. The screenshot run writes 16 PNGs under build-direct/screens. It temporarily adds extra fictional text files for the cancellation screen.

Separate interactive Windows smoke tests open real windows. `tools/picker.ps1` drives the Windows folder picker with an invented folder. Run `python tools/shell-smoke.py` to ask Explorer and the default TXT app to open a generated source. These tests can leave windows open.

The application and doctest executable are under build-direct. The browser test uses installed Edge with an isolated profile and Node 20. The HTTP and Edge gates supply a folder argument in place of the interactive picker and use random test passphrases. They exercise the real personal backend with separate temporary folders. They never launch the original files as programs.

Baseline-only evidence is in build-direct/baseline-build.log, baseline-test.log and baseline-import.log. The baseline readback helper in build-direct/readback.cpp verifies the original CLI's index without adding a user. Compile that helper against the original baseline core objects before running tools/baseline.py on the baseline. Current sources and test entries are also registered in CMakeLists.txt for a future CMake run.
