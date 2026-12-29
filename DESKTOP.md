# Personal folder library (local prototype)

Run **Start Personal.bat** from this clone after building. Choose a dedicated folder of trusted fictional documents in the Windows picker. Enter and confirm a unique test passphrase of at least 15 characters in the console. Keep the console open while searching. Returning to the same folder path reopens its library with the same passphrase. There is no password recovery. Close the console to stop the process. Signing out of the web session alone does not stop it.

## Try it

1. Select **Import folder**. Subfolders are included. Files are identified by their relative path. TXT, MD, MARKDOWN, HTML, HTM, DOCX and machine-readable PDFs use the built-in extractors. Limits are 16 MiB per file, 2 MiB extracted text per document and 64 MiB of new text per batch. Use small folders. Staging is in memory. Scans have no OCR and PDF pages are unavailable.
2. Review **File report** for skipped files. Cancellation is cooperative between files, before saving begins. Successful documents are saved together. Failed replacements keep their last indexed copy. A directory traversal error can abort the entire scan without a report.
3. Search and choose **Verify original** to compare extracted text with the indexed copy. Verification checks bytes at that moment. Extraction may lose details. **Open original** hands a matching trusted document to the default Windows app. **Show in folder** asks Explorer to select it. External apps can use the network, run active content or store history. Do not use untrusted or concurrently modified folders.
4. After an edit, **Check original again** and **Reindex** update a single file. **Refresh library** previews the whole tree. Confirm to apply changes, or discard. A different snapshot at apply time requires a new preview. Files are read sequentially, without a filesystem lock. Missing files stay indexed even after confirmation. Reconnect an unavailable folder and refresh again.
5. **Remove from index** removes a searchable record. Originals and backups remain and no secure erasure is promised. Refresh can add it again. Renames appear as a missing path and a new path. Moving the root changes the selected library.

## Storage and scope

The launcher uses personal-vault/<folder-path-hash> and build-direct/personal-state within this clone. A one-use URL fragment opens the local browser session. Do not share the link. Personal-mode search and view requests omit query and filename audit entries. Library writes record operation and document count. Other modes, browser history and OS artifacts have separate behavior. There is no claim of audited privacy or offline operation. Use only fictional files. Do not mix conventional/demo vaults with personal libraries.

## Direct MinGW build and local tests

Run from the clone root in PowerShell. CMake and CTest are not invoked.

```powershell
python tools/direct.py
$env:TMP=$env:TEMP=(Resolve-Path build-direct).Path
$env:VAULTSEARCH_STATE_DIR="$env:TEMP\state"
.\build-direct\vault_tests.exe
python -u tools/gate.py
python tools/mixed.py
node --experimental-websocket tools/browser-gate.mjs
node --experimental-websocket tools/browser-gate.mjs --screens
```

This workspace already has a clean 25-file example at `build-direct/Example-Ridge`. To recreate it in a fresh clone, run `python tools/mixed.py build-direct/Example-Ridge` once and select that folder. The generator requires a new path. The screenshot run writes 16 PNGs under build-direct/screens. It temporarily adds extra fictional text files for the cancellation screen.

Separate interactive Windows smoke tests open real applications. Run `.\tools\picker.ps1` from PowerShell 7 to drive the batch and native picker with a generated path and random passphrase. It stops its own server and leaves a test vault under personal-vault and a picker screenshot at build-direct/picker.png (the screenshot may include Windows account labels). Run `python tools/shell-smoke.py` to ask Explorer and the default TXT app to open a generated source. These tests can leave windows open.

The application and doctest executable are under build-direct. The browser test uses installed Edge with an isolated profile and Node 20. The HTTP and Edge gates supply a folder argument in place of the interactive picker and use random test passphrases. They exercise the real personal backend with separate temporary folders. They never launch the original files as programs.

Baseline-only evidence is in build-direct/baseline-build.log, baseline-test.log and baseline-import.log. The baseline readback helper in build-direct/readback.cpp verifies the original CLI's index without adding a user. Compile that helper against the original baseline core objects before running tools/baseline.py on the baseline. Current sources and test entries are also registered in CMakeLists.txt for a future CMake run.
