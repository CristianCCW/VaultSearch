# Your own documents, with people and roles

`vaultsearch` stands for the program you built or unpacked: `./build/vaultsearch`, `.\build\Release\vaultsearch.exe`, or `./vaultsearch` in a package.

```sh
vaultsearch init                                          # asks for a passphrase of at least 15 characters
vaultsearch role add staff
vaultsearch role add contractor
vaultsearch role add legal --includes staff
vaultsearch user add jane --clearance CONFIDENTIAL --roles legal          # asks for a password, also 15 or more
vaultsearch user add sam --clearance INTERNAL --roles auditor               # may read the audit log
vaultsearch import ./contracts --level CONFIDENTIAL --roles legal   # PDF, Word, Excel, PowerPoint, CSV, HTML, text
vaultsearch ingest records.jsonl
vaultsearch serve
vaultsearch user token jane                                  # lets an AI assistant search as jane, see assistants.md
```

A file that cannot be read does not stop an import: it is listed with the reason, for example that it is a scan or protected. Importing a folder again only processes what changed. What an Office file hides, such as a hidden sheet or slide, is left out, because everyone with the right to the document would see it. Documents are stored in parts of 2,000, so an interrupted import continues where it stopped, and a long one does not hold up changes to users and rights. If someone removes or changes a document while an import is replacing it, their change stands and the import lists the document. A document's id is the folder's name and the path in it, such as `contracts/2026/lease.pdf`, of at most 1,024 bytes. Files that were deleted from the folder stay in the vault until you `remove` them.

Each line of a `.jsonl` file is one document. The access fields are required, and a misspelled field or role stops the import:

```json
{"id": "HR-7", "title": "Leave policy", "text": "...", "classification": "INTERNAL", "roles": ["staff"], "deny_roles": ["contractor"],
 "summary": "How many days off you get and how to ask for them."}
```

The optional `summary` (up to 500 characters) is worth writing for documents full of official language: it improved everyday questions more than any other change. Put each document on one line; the example is wrapped to be readable.

A role of `"*"` means every signed-in user. Changes to users, roles and documents apply to a running server immediately. Run `vaultsearch --help` for everything else.

To back up a vault, copy its folder while no change is being made. If you restore an older copy, VaultSearch refuses it, because that is also what an attacker would do to bring back old rights. Run `vaultsearch audit accept-restore` to confirm that it was you.

To teach it your organisation's own expressions, add lines to `models/glossary.txt`, such as `Project Atlas; sensor platform | the green box; that thing in the warehouse`. The glossary is not encrypted and works for everyone, so keep secrets out of it.

## Your files in the demo

Leave the demo running and import some in a second window. They can be found at once:

```sh
vaultsearch import ./my-folder --vault demo-vault --level INTERNAL --roles employee    # passphrase: demo-vault-not-for-real-data
```
