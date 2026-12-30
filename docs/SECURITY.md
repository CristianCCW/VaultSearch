# Security design

## What is protected, and from whom

| Someone who… | …cannot |
| --- | --- |
| is signed in with limited rights | read, find, count or infer the existence of documents they may not read, through results, scores, snippets, error messages or document links |
| is not signed in | use anything but the sign-in page |
| copies the vault directory | read documents, vectors, users, roles or the audit log without the passphrase |
| can put a malicious PDF, Office file or web page into a folder you import | run code or exhaust memory: the parsers check every bound, limit the size and the number of everything they unpack or keep and are fuzzed with memory checkers |
| can modify the vault directory | change a file without detection, bring back an older copy of it or of the whole directory, or edit, reorder, insert or remove audit records |
| runs a malicious website you visit | make your browser query the local server |

## How

**One decision, enforced by types.** `AccessContext::canRead` is the only access check. An `AccessContext` can only be created by `Policy`, and search code can only reach documents through an `AuthorizedView` built from one. Reading requires clearance at or above the document's level, at least one allowed role, and no denied role. A document without roles is readable by nobody.

**Hidden documents have no influence.** The index is split by access rule, and statistics are computed from the readable parts only. `tests/test_security.cpp` compares each user's results with an index that never contained the hidden documents and requires identical bits. Another test does so with 4,000 random access rules. `vaultsearch leaks` repeats that for all demo questions and counts how often a design that filters results afterwards would differ. Plain descriptions share the access rule of their document, and the second look only sees readable documents.

**What a file hides stays hidden.** Everyone who may open a document in VaultSearch sees all of its indexed text. Hidden sheets, rows, columns, slides and text, deleted text under tracked changes, and comments in Office files are therefore left out of an import. Speaker notes, headers and footnotes are not hidden and are included. Macros are never run.

**Rights are current.** Every request re-evaluates the live policy. Revocation, a password change or a removed document takes effect on the next request. If the policy cannot be read, requests fail.

**Storage.** A random 256-bit master key is wrapped with a key derived from the passphrase (Argon2id, 64 MiB, 3 passes). Each file has its own derived key and is sealed with XChaCha20-Poly1305 under its own name, so files cannot be swapped. The primitives come from Monocypher.

**Audit.** Each record is sealed with its number and the tag of the previous one, and a separate sealed counter detects a cut-off end. Saves of the policy, the index and the passphrase header are recorded with a version number, so a single file cannot be swapped for its own older copy. A witness of the newest record is kept outside the vault, so replacing the whole directory with an older copy is refused as well. After restoring a backup on purpose, run `vaultsearch audit accept-restore`; the log records it. An answer or an administrative change is released only after its record is on disk.

**Web.** The server listens on 127.0.0.1 only. It checks the Host header (DNS rebinding), Origin and content type (cross-site requests), and sends a strict Content Security Policy; the page inserts text only as text. Session tokens are random, stored hashed, `HttpOnly` and `SameSite=Strict`, with 15 minutes idle and 8 hours total lifetime. Five failed sign-ins start a growing delay, and unknown names behave like known ones. The table of failed sign-ins has a fixed size, so a flood of invented names cannot exhaust memory. Text printed to a terminal is stripped of control sequences.

**Assistants.** `/mcp` takes a token instead of a password. A token is 256 random bits, stored hashed, belongs to one person and ends after a set time, with a new password, when the account is disabled, or on request. It opens nothing else, and every use is checked against the live policy and audited. [What this does not protect](assistants.md#what-is-protected-and-what-is-not) is mainly what happens to a text after the assistant has read it.

## Known limits

- The glossary (`models/glossary.txt`) and the model files are not encrypted, and the interface shows matching glossary terms to everyone. Keep confidential names out of it. Whether an entry is used depends only on the question and on documents the user may read.
- **A new passphrase does not change the master key.** Someone who has both an old copy of `vault.json` and the old passphrase can still decrypt the vault with other tools, although VaultSearch refuses the old header. If a passphrase leaked, make a new vault and import the documents again.
- **The operator is trusted.** Whoever has the passphrase can decrypt everything and act as any user from the command line. Those uses are audited.
- **Auditors see questions and document identifiers.** The audit log holds what people asked and which documents they were shown, including documents the auditor may not open. Give that role accordingly.
- **Memory is not protected.** While the program runs, the index and keys are in memory, readable by an administrator of the machine.
- **Rollback on another computer.** The witness lies in the user's own state folder (`%LOCALAPPDATA%\VaultSearch`, or `~/.local/state/vaultsearch`). Someone who can change that folder as well as the vault can hide a rollback, and a computer that has never opened the vault cannot recognize one; it says so. Point `VAULTSEARCH_STATE_DIR` at a place that an attacker of the vault cannot write, such as a different disk, for more protection, or compare the record count and tag from `vaultsearch audit verify` with a note kept elsewhere.
- **Timing.** Hidden parts are never scanned for a search, and [the time of a search did not tell](evaluation.md#does-the-time-tell) whether hidden documents contain a word. But query time depends on how much the user may read, and shared CPU load is observable in principle. The program does not claim constant time.
- **Sign-in delays can be provoked.** Someone can delay another person's sign-in by failing on purpose. Existing sessions are unaffected.
- **Networks need a proxy.** There is no built-in TLS. To serve other machines, put a TLS reverse proxy in front and use `--allow-host` and `--secure-cookie`.
- **Classification is your input.** The program enforces the labels it is given and cannot tell when a document is labelled wrongly.
- The code has not been independently audited.
