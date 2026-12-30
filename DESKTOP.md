# VaultSearch Desktop

Ask a question about a folder of your own files. VaultSearch finds the passage even if it uses other words, marks the likely answer, and shows it next to the original so you can check it. For Windows 11.

![Two versions of a file give different answers, and the page says so](docs/images/desktop.png)

**[Download](https://github.com/CristianCCW/VaultSearch/releases/latest)** the `VaultSearch-Desktop` zip, unpack it and open **VaultSearch Desktop.exe**. It is not code-signed, so Windows may warn you; compare the SHA-256 with the one on the download page.

1. Choose a folder. To try it safely, take `Example files` from the package.
2. Your browser opens. Choose a passphrase of at least 15 characters. **Nobody can recover it.**
3. Select **Import folder**, then ask.

Nothing leaves your computer. There is no account, no telemetry and no update check.

## What the results mean

- **Likely answer**: these words seem to answer the question. They are marked in the passage. Check it: about one in five questions without an answer still gets a wrong one ([test](docs/answers.md)).
- **Versions of this file differ**: two versions give different answers. Both are shown, and you decide which one counts.
- **Strong match**: for keywords and yes-or-no questions. The passage is close to what you typed.
- **Related, but may not answer this**: the right topic, but no answer stands out or the passage lacks what you asked for, such as an amount.
- **No good match**: only the closest files are shown.

**Verify original** compares the passage with the file as it is now. **Open original** starts the usual Windows program for it, and **Show in folder** opens Explorer.

## When files change

**Refresh library** lists what is new, changed or missing, and changes nothing until you confirm. **Check original again** and **Reindex** do the same for one file. Files that disappeared stay searchable until you choose **Remove from index**. That removes the indexed text, never the file.

## What it reads

Text, Markdown, HTML, Word (`.docx`) and PDFs that contain text, with subfolders. In a PDF, results name the page. Not scanned pages, Excel, PowerPoint, e-mail or old `.doc` files. English works best.

Limits: 16 MB per file, 2 MB of text per file, 64 MB of new text per import. Tested up to 3,000 files. **File report** lists every file that was skipped, and why.

## Your data

VaultSearch keeps an encrypted copy of the text in `%LOCALAPPDATA%\VaultSearch`. Your files are neither changed nor encrypted. **Lock** closes the library, **Quit** ends the program. It locks itself after 15 minutes without use and ends an hour after the last one. To remove everything, quit it and delete that folder and the program.

Someone who uses your Windows account can read your original files anyway, and the memory of the open program. Browser history and Windows keep records of their own.

It is a search tool without an independent audit, and not legal or compliance advice. [What was tested and what failed](docs/personal-reliability.md) · [For developers](docs/desktop-development.md)
