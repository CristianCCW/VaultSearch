# Personal text library (local prototype)

Run **Start Personal.bat** from this clone after building. Choose a small folder of fictional UTF-8 .txt files in the Windows picker. Enter and confirm a unique test passphrase of at least 15 characters in the console. Keep the console open while searching. Returning to the same folder path reopens its library with the same passphrase. There is no password recovery. Close the console to stop the process. Signing out of the web session alone does not stop it.

## Try it

1. Select **Import folder**. Only top-level .txt files up to 1 MiB each are supported. Other file types, links and subdirectories are reported. Use small test folders. The batch is embedded in memory.
2. Search for a question. Select a hit or expand the indexed file list and select **Verify original**. The viewer reads the current file directly from disk, compares the digest and shows source text above indexed text. It does not launch an external editor. Verification is a point-in-time check, not background monitoring.
3. Edit the original and select **Check original again**. A changed or unavailable source is flagged. Select **Reindex** to replace the indexed version. A failed read retains the last indexed copy.
4. **Remove from index** removes the searchable record. It does not remove originals or backups or promise secure erasure. Importing the entire folder again can add the file back. A renamed file counts as a separate file. A moved root folder selects a different library.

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
node --experimental-websocket tools/browser-gate.mjs
```

The application and doctest executable are under build-direct. The browser test uses installed Edge with an isolated profile and Node 20. The gates supply a folder argument in place of the interactive picker and use random test passphrases. They exercise the real personal backend with separate temporary folders. They never launch the original files as programs.

Baseline-only evidence is in build-direct/baseline-build.log, baseline-test.log and baseline-import.log. The baseline readback helper in build-direct/readback.cpp verifies the original CLI's index without adding a user. Compile that helper against the original baseline core objects before running tools/baseline.py on the baseline. Current sources and test entries are also registered in CMakeLists.txt for a future CMake run.
