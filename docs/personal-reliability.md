# Reliability of the personal library

**Verdict: ready for a small supervised trial with people who know its limits, not for unattended reliance.** It is stable
in these tests and warns about most questions that the files cannot answer. It still calls 4 of 20 such
questions a strong match, so checking the original stays part of the job.

> The tables below describe the first check, which only looked for a kind of fact. Since then the program also reads the best passages
> for the answer. That lowered false strong matches from 9 to 4 of 20 here, and from 405 to 93 of 500 on questions nobody here
> had seen before: [docs/answers.md](answers.md).

## Questions on 300 untidy files

60 questions on 300 invented files with vague names, mixed formats, long documents and conflicting versions.
[Questions](reliability-key.tsv) and [decision rule](reliability-protocol.md) were committed in 29ef7db and the files and scoring in the
next commit, before the check existed. [Every ranked list](reliability-results.json).

| | Before | After |
| --- | ---: | ---: |
| Right file first (40 answerable) | 34 | 34 |
| Right file in the first three | 35 | 35 |
| MRR@10 | 0.8801 | 0.8801 |
| First result right and holding the fact | 34 | 34 |
| …of those, wrongly warned about | 0 | 1 |
| Wrong first result shown as a strong match (answerable) | 6 | 6 |
| Strong match shown for a question without an answer (of 20) | 20 | 9 |

The order of results is identical, only the label differs. The rule asked for at least five fewer false strong matches, at most
two more wrong warnings and no more unsupported strong ones. It was met, so the check stays.

**This was not a blind test.** The check was written by someone who had read the questions. It was adjusted only on
[separate questions](../tools/dev-evidence.py) and not changed after its first run on this set. Later reruns gave the same figures. The files are generated, so real
folders will differ. A fair next test needs questions and files from somebody else.

### Everything that went wrong

| Question | Right file | Shown as | First result |
| --- | --- | --- | --- |
| Which vendor installs Delta fencing? | rank 9 | strong | Inbox/untitled 8.docx |
| When is the Delta fencing inspection? | rank 4 | strong | Inbox/untitled 8.docx |
| Who at our office signs off on Delta fencing? | none exists | strong | Inbox/untitled 8.docx |
| Which vendor prints Summit badges? | none exists | strong | Shared/New Document (24).pdf |
| What is the Opal calibration fee? | rank 3 | strong | Shared/New Document (34).pdf |
| Which vendor performs Opal calibration? | none exists | strong | Shared/New Document (34).pdf |
| How many children can the Falcon nursery accept? | none exists | strong | Case 08/Notes.txt |
| Who reviews Lagoon sampling results? | rank 1 | related | Case 11/Notes.txt |
| How much is the Polar locker key deposit? | none exists | strong | Shared/Old/DOC_00070.txt |
| When is the next Topaz payroll audit? | none exists | strong | Inbox/Copy of file 84.pdf |
| Who authorizes Nimbus antenna installation? | none exists | strong | Case 15/Notes.txt |
| How much is Jasper server recovery? | none exists | strong | Inbox/DOC_00092.html |
| How much is the Lantern translation retainer? | rank 6 | strong | Shared/scan0106.md |
| Which vendor performs Lantern translation? | none exists | strong | Shared/misc-108.docx |
| Who directs Maple recycling? | rank 5 | strong | Team/Drafts/New Document (120).txt |
| Which company collects Maple recycling? | rank 7 | strong | Team/Drafts/New Document (120).txt |

The usual cause is a neighbour about another "Opal" or "Maple" matter that contains the right kind of fact. The check looks for
a kind of fact, for example any amount of money. It does not understand whether it is the right one.

## Size

Generated notes of about 2 KB, one laptop with 12 logical processors, 10 used. One run each.

| | 1,000 files | 3,000 files |
| --- | ---: | ---: |
| First import | 64 s | 214 s |
| Peak memory | 155 MB | 268 MB |
| Search, median and slowest of 40 | 32 and 148 ms | 33 and 339 ms |
| Refresh preview without changes | 2.0 s | 6.1 s |
| Preview and add one file | 4.3 s | 12.9 s |
| Start of the program with a passphrase supplied | 0.4 s | 0.6 s |

Two faults came to light and were fixed. A reference such as ZX-00123 inside a file came first in only 5 of 40 searches and now does
in 40 of 40. Files were embedded one after another, and 1,000 took 129 s. The project's own evaluation gives the same
figures as before.

## Interruptions

The process was killed while scanning, at three points while reading and repeatedly around saving, twelve times in a row in the last
run. Each time the library opened, searched and verified. A change was there completely or not at all. An import that is killed
before saving starts again from the beginning. Power loss was not tested.

A first setup that is interrupted used to block the folder for good. The remains are now set aside and setup can be repeated.
One subfolder that cannot be opened no longer stops an import. It is listed in the report.

## Local security review

| Checked | Result | Test |
| --- | --- | --- |
| Reachable from this computer only | Yes, other addresses do not answer | a personal server answers only its own page |
| Other websites and DNS rebinding | Refused by Host, Origin and content type | same |
| Another local program choosing the passphrase first | Refused, needs the single-use code of the launcher | a new library is set up only from the launched page |
| Guessing the passphrase | Delayed after five attempts | guessing a personal passphrase is slowed down |
| Unattended computer | Locks after 15 minutes, ends an hour after the last use | an unattended personal library locks itself |
| Copied session cookie after locking | Useless | a new library… |
| Paths, junctions, hard links, alternate streams, device names | Refused for every action | nothing outside the chosen folder |
| Markup in names and text | Stays text, also in a real browser | file names and text…, `browser-gate.mjs --setup` |

The review also found a race: a library could lock again in the moment after a correct passphrase. It is fixed and has a test
that fails on the old order. This was a review by the AI that wrote part of the code, not an independent audit. A program running as
the same Windows user can read the original files and the memory of VaultSearch anyway.

## Not tested

Another computer, Windows 10, OneDrive files that are not downloaded, antivirus and SmartScreen, screen readers, real client documents,
and libraries above 3,000 files. (The package built with CMake and Visual C++ is tried in a real browser by the Release workflow.)

Work after 29ef7db was done with Claude (AI assistance), earlier work on this branch with OpenAI Codex (AI assistance).
