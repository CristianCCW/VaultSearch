**Try it without installing anything:** [the whole demo in your browser](https://cristianccw.github.io/VaultSearch/demo/). Two people ask the same question, and you see what each may find.

**Search your own files on Windows:** download `VaultSearch-Desktop`, unpack it, open `VaultSearch Desktop.exe` and choose a folder. "Example files" is included for a first try.

**Run the demo or your own server:** download `VaultSearch-Windows-x64` and open `Start demo.bat`, or `VaultSearch-Linux-x64` and run `./vaultsearch demo --open`.

**Test your own search for leaks:** [permleak](https://github.com/CristianCCW/permleak) is one Python file. It comes with [results for ten search engines](https://github.com/CristianCCW/permleak/blob/main/RESULTS.md) and what stopped the leak in each.

New since 1.2:

- **Two people side by side.** The demo answers one question for both and shows what one shared index would have given away.
- **Assistants with one person's rights.** Claude and other programs that speak the Model Context Protocol can search a vault as a person, and find only what that person may see ([how](https://github.com/CristianCCW/VaultSearch/blob/main/docs/assistants.md)).
- **The answer, or an honest no.** VaultSearch Desktop marks the words that answer a question. On 500 questions without an answer, wrong "strong matches" fell from 405 to 95 ([the test](https://github.com/CristianCCW/VaultSearch/blob/main/docs/answers.md)).
- **The clock does not tell either.** In a shared index, one search is enough to notice that hidden documents contain a word, because it takes longer. [Measured](https://github.com/CristianCCW/VaultSearch/blob/main/docs/evaluation.md#does-the-time-tell): not here.
- **More files.** Excel, PowerPoint and CSV, tables and notes in Word, and the page, slide or sheet where a result stands.
- **Rare names in long files** are found and shown: 151 of 160 instead of 86.
- **Many access rules.** The cost is [measured up to 100,000 rules](https://github.com/CristianCCW/VaultSearch/blob/main/docs/access-rules.md), and a person with few roles pays only for those.
- **Faster in a large vault.** With 98,000 passages on a laptop, a search takes 0.07 seconds instead of 0.12 ([measured](https://github.com/CristianCCW/VaultSearch/blob/main/docs/evaluation.md#a-large-vault-on-a-laptop)).
- **ARM processors.** Vector code for them, and checks on ARM Linux and macOS. For a Mac, build it from the source for now.

Vaults and libraries from 1.2 open as before. After "Refresh", PDF and Word files are read once more, for pages and tables.

**Before you run it:** the programs are not code-signed, so Windows may warn you. Compare the file with `SHA256SUMS.txt`. There has been no independent security audit. [What was measured, and what fails](https://github.com/CristianCCW/VaultSearch/blob/main/docs/personal-reliability.md). Built with AI assistance.
