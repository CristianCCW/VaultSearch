**Search your own files on Windows:** download `VaultSearch-Desktop`, unpack it, open `VaultSearch Desktop.exe` and choose a folder. "Example files" is included for a first try.

**See how permissions change results:** download `VaultSearch-Windows-x64` and open `Start demo.bat`, or `VaultSearch-Linux-x64` and run `./vaultsearch demo --open`.

**Test your own search for leaks:** [permleak](https://github.com/CristianCCW/permleak) is one Python file. It comes with [results for ten search engines](https://github.com/CristianCCW/permleak/blob/main/RESULTS.md) and what stopped the leak in each.

New since 1.1: the desktop program, warnings when a passage lacks the kind of fact asked for, notices about similar versions of a file, faster imports, and Windows programs that need no Visual C++ redistributable.

**Before you run it:** the programs are not code-signed, so Windows may warn you. Compare the file with `SHA256SUMS.txt`. There has been no independent security audit. [What was measured, and what fails](https://github.com/CristianCCW/VaultSearch/blob/main/docs/personal-reliability.md). Built with AI assistance.
