# Personal folder retrieval

**Verdict — needs work.** On 32 answerable questions, hybrid put the right file first 31 times, compared with 21 for VaultSearch keywords and 7 for literal all-words matching. Meaning-only tied hybrid. The decisive weakness is missing evidence. Seven of eight unanswerable questions still received unflagged hybrid results. A travel approval policy does not establish who pays for a stolen laptop.

The filter shortened lists without improving top-1, top-3 or MRR. Hybrid returned 341 documents across 40 requests before and 268 after. On the eight negatives it went from 71 documents to 48. The one negative that became empty (parental leave) already carried a weak warning. Unflagged negatives stayed at seven. We did not label every secondary hit, so fewer results alone does not prove higher precision.

Hybrid ranked backup above transmission protection on the data-in-transit question. Meaning-only ranked controlled maintenance above media sanitization on wiping storage. Both correct documents were second. With only eight examples per category, a single ranking change moves a category by 12.5 percentage points.

Keywords warned on all eight negatives, but also on 24 of 32 positives. Literal matching returned nothing for all eight negatives and missed 24 positives entirely. Neither behavior is a reliable way to decide that evidence is absent.

## How to read this test

- [Questions and accepted answers](personal-key.tsv) and [protocol](personal-protocol.md) were committed in cb5d35e before evaluation. The later count clarification specifies 16 distinct named NIST controls and four distractors. The key stayed unchanged. The 20 public controls use title and body from data/nist/nist.jsonl (SP 800-53 Rev. 5, release 5.2.0), without summaries. The other 20 are new fictional procedures, four each in TXT, Markdown, HTML, DOCX and text PDF. [Generator](../tools/personal_corpus.py) frozen in 4635a2f.
- The real personal importer read 40/40 files on both builds. Every stored body matched the export after removing whitespace and the initial Markdown marker. Each positive has one accepted document. We score retrieval, not automatic answers, exact snippet support or time to verify. MRR@10 averages reciprocal rank, zero outside ten. Top metrics exclude negatives. Empty, weak nonempty and unflagged nonempty columns count queries, not individual documents. All-words has no warning system.
- Before is the existing direct MinGW binary from the prior slice. After uses the 376b039 hybrid filter. Only the presentation changed subsequently. [Raw observations](personal-results.json) record executable and key hashes, every ranked list, flags and times. Each version used a fresh vault, three worker threads and one pass. Every question was sent verbatim, rotating mode order. Native timings include a fresh loopback HTTP request and JSON parsing. The literal comparator scans pretokenized sets in Python in-process, requiring every case-folded word, including question words, across the relative path and extracted text. Ties use path order. Its timing excludes extraction and transport. It is a deliberately simple baseline and can be particularly brittle for natural-language questions.
- Indexing is one shared operation on the entire library before questions are asked. No category-specific index exists. Import time covers the import request including extraction, embedding and saving, excluding launcher startup and corpus generation. Comparator preparation is incremental. Query time is the arithmetic mean in milliseconds for the indicated rows. Before ran first, cache effects are possible, and these are single-machine observations.
- The independent [development set](../tools/dev-personal.py) contains seven different files and six questions. The personal hybrid endpoint now drops a candidate only if both semantic relevance is below 0.12 and keyword coverage is below 0.15, after ranking. The former-employee development query kept Exit.txt first and dropped four incidental hits, including two containing “retain”. All four answerable development queries kept their first hit. Both negatives became or stayed empty. This is a heuristic and can hide useful material. The frozen questions were never used to adjust it.
- No evidence of willingness to pay follows from this exercise. The same author prepared the questions and fictional policies, some NIST content may be familiar to the model or glossary, and filenames expose identifiers. The corpus is small and clean. The next test should use a fresh independently labeled set with long, conflicting revisions and near-miss questions, measuring source verification time and false confidence separately.

## Reproduction

Use the direct compiler workflow in [DESKTOP.md](../DESKTOP.md). Preserve the prior executable as build-direct/before-personal.exe before building the updated version. The benchmark scripts use new temporary directories inside build-direct. Run python tools/personal_bench.py before and then python tools/personal_bench.py after from the clone root, separately from other tests. Each writes a personal-before.json or personal-after.json file in build-direct. The committed results preserve the original run as a two-element JSON array in before/after order. Run python tools/personal_report.py to rebuild the tables from that array.

## Before filtering

One shared import of 40 files took 3673.7 ms. The separate all-words token index took 4.63 ms from extracted bodies. Failed imports: 0.

| Category | Mode | Top 1 | Top 3 | MRR@10 | Empty | Weak hits | Unflagged hits | Mean ms |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| answerable | Hybrid | 31/32 | 32/32 | 0.9844 | 0 | 0 | 32 | 30.331 |
| answerable | Meaning | 31/32 | 32/32 | 0.9844 | 0 | 3 | 29 | 20.719 |
| answerable | Keywords | 21/32 | 25/32 | 0.7233 | 0 | 24 | 8 | 14.261 |
| answerable | All words | 7/32 | 8/32 | 0.2344 | 24 | 0 | 8 | 0.029 |
| identifier | Hybrid | 8/8 | 8/8 | 1.0000 | 0 | 0 | 8 | 22.824 |
| identifier | Meaning | 8/8 | 8/8 | 1.0000 | 0 | 3 | 5 | 16.151 |
| identifier | Keywords | 8/8 | 8/8 | 1.0000 | 0 | 2 | 6 | 13.854 |
| identifier | All words | 7/8 | 8/8 | 0.9375 | 0 | 0 | 8 | 0.027 |
| paraphrase | Hybrid | 8/8 | 8/8 | 1.0000 | 0 | 0 | 8 | 26.360 |
| paraphrase | Meaning | 8/8 | 8/8 | 1.0000 | 0 | 0 | 8 | 20.959 |
| paraphrase | Keywords | 4/8 | 6/8 | 0.6250 | 0 | 8 | 0 | 10.971 |
| paraphrase | All words | 0/8 | 0/8 | 0.0000 | 8 | 0 | 0 | 0.031 |
| terminology | Hybrid | 7/8 | 8/8 | 0.9375 | 0 | 0 | 8 | 48.673 |
| terminology | Meaning | 7/8 | 8/8 | 0.9375 | 0 | 0 | 8 | 21.112 |
| terminology | Keywords | 1/8 | 3/8 | 0.2681 | 0 | 8 | 0 | 13.653 |
| terminology | All words | 0/8 | 0/8 | 0.0000 | 8 | 0 | 0 | 0.026 |
| fact | Hybrid | 8/8 | 8/8 | 1.0000 | 0 | 0 | 8 | 23.468 |
| fact | Meaning | 8/8 | 8/8 | 1.0000 | 0 | 0 | 8 | 24.654 |
| fact | Keywords | 8/8 | 8/8 | 1.0000 | 0 | 6 | 2 | 18.568 |
| fact | All words | 0/8 | 0/8 | 0.0000 | 8 | 0 | 0 | 0.030 |
| absent | Hybrid | — | — | — | 0 | 1 | 7 | 38.085 |
| absent | Meaning | — | — | — | 0 | 1 | 7 | 22.920 |
| absent | Keywords | — | — | — | 0 | 8 | 0 | 13.673 |
| absent | All words | — | — | — | 8 | 0 | 0 | 0.029 |
| all 40 | Hybrid | — | — | — | 0 | 1 | 39 | 31.882 |
| all 40 | Meaning | — | — | — | 0 | 4 | 36 | 21.159 |
| all 40 | Keywords | — | — | — | 0 | 32 | 8 | 14.144 |
| all 40 | All words | — | — | — | 32 | 0 | 8 | 0.029 |

## After filtering

One shared import of 40 files took 3395.8 ms. The separate all-words token index took 2.62 ms from extracted bodies. Failed imports: 0.

| Category | Mode | Top 1 | Top 3 | MRR@10 | Empty | Weak hits | Unflagged hits | Mean ms |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| answerable | Hybrid | 31/32 | 32/32 | 0.9844 | 0 | 0 | 32 | 31.049 |
| answerable | Meaning | 31/32 | 32/32 | 0.9844 | 0 | 3 | 29 | 19.066 |
| answerable | Keywords | 21/32 | 25/32 | 0.7233 | 0 | 24 | 8 | 14.679 |
| answerable | All words | 7/32 | 8/32 | 0.2344 | 24 | 0 | 8 | 0.026 |
| identifier | Hybrid | 8/8 | 8/8 | 1.0000 | 0 | 0 | 8 | 27.388 |
| identifier | Meaning | 8/8 | 8/8 | 1.0000 | 0 | 3 | 5 | 10.145 |
| identifier | Keywords | 8/8 | 8/8 | 1.0000 | 0 | 2 | 6 | 13.306 |
| identifier | All words | 7/8 | 8/8 | 0.9375 | 0 | 0 | 8 | 0.025 |
| paraphrase | Hybrid | 8/8 | 8/8 | 1.0000 | 0 | 0 | 8 | 25.843 |
| paraphrase | Meaning | 8/8 | 8/8 | 1.0000 | 0 | 0 | 8 | 20.745 |
| paraphrase | Keywords | 4/8 | 6/8 | 0.6250 | 0 | 8 | 0 | 11.655 |
| paraphrase | All words | 0/8 | 0/8 | 0.0000 | 8 | 0 | 0 | 0.025 |
| terminology | Hybrid | 7/8 | 8/8 | 0.9375 | 0 | 0 | 8 | 49.676 |
| terminology | Meaning | 7/8 | 8/8 | 0.9375 | 0 | 0 | 8 | 22.583 |
| terminology | Keywords | 1/8 | 3/8 | 0.2681 | 0 | 8 | 0 | 19.714 |
| terminology | All words | 0/8 | 0/8 | 0.0000 | 8 | 0 | 0 | 0.027 |
| fact | Hybrid | 8/8 | 8/8 | 1.0000 | 0 | 0 | 8 | 21.288 |
| fact | Meaning | 8/8 | 8/8 | 1.0000 | 0 | 0 | 8 | 22.790 |
| fact | Keywords | 8/8 | 8/8 | 1.0000 | 0 | 6 | 2 | 14.041 |
| fact | All words | 0/8 | 0/8 | 0.0000 | 8 | 0 | 0 | 0.028 |
| absent | Hybrid | — | — | — | 1 | 0 | 7 | 35.055 |
| absent | Meaning | — | — | — | 0 | 1 | 7 | 18.398 |
| absent | Keywords | — | — | — | 0 | 8 | 0 | 11.396 |
| absent | All words | — | — | — | 8 | 0 | 0 | 0.027 |
| all 40 | Hybrid | — | — | — | 1 | 0 | 39 | 31.850 |
| all 40 | Meaning | — | — | — | 0 | 4 | 36 | 18.932 |
| all 40 | Keywords | — | — | — | 0 | 32 | 8 | 14.022 |
| all 40 | All words | — | — | — | 32 | 0 | 8 | 0.027 |

## Failure ledger

Numbers follow the [frozen key](personal-key.tsv). Every non-first positive, weak positive and nonempty negative appears below. A cell shows the rank of the accepted source and the first returned path. Miss means outside the first ten. Empty means no documents. A dash means a correct first result without warning or a correct empty negative. W marks a weak warning. Where a result changed, the left side is before and the right side is after.

| # | Question | Hybrid | Meaning | Keywords | All words |
|---:|---|---|---|---|---|
| 1 | AC-7 | — | — | 1 W NIST/AC-7.txt | — |
| 2 | AU-8 | — | 1 W NIST/AU-8.txt | — | — |
| 4 | IR-4 | — | — | 1 W NIST/IR-4.txt | — |
| 5 | SC-28 | — | 1 W NIST/SC-28.txt | — | 2 NIST/IA-5.txt |
| 8 | KS-305 | — | 1 W Ops/Custody.md | — | — |
| 9 | Which NIST control calls for a lock when a device sits idle? | — | — | 1 W NIST/AC-11.txt | empty |
| 10 | Where does NIST require keeping a record of facility guests? | — | — | 2 W Ops/Facilities.html | empty |
| 11 | Which NIST requirement says to test patches for side effects before deployment? | — | — | 1 W NIST/SI-2.txt | empty |
| 12 | What NIST rule covers limiting how people connect from outside the office? | — | — | 2 W NIST/SC-28.txt | empty |
| 13 | Who signs off before staff can take a notebook computer overseas? | — | — | miss W Ops/Warehouse.docx | empty |
| 14 | What happens if the reception desk finds an unattended parcel? | — | — | 1 W Ops/Reception.pdf | empty |
| 15 | How do we make sure a restored archive is usable? | — | — | 1 W Ops/Recovery.docx | empty |
| 16 | Which team checks whether permissions are still needed after a department transfer? | — | — | miss W NIST/MA-2.txt | empty |
| 17 | Which NIST control covers wiping storage before reuse? | — | 2 NIST/MA-2.txt | 2 W NIST/SC-28.txt | empty |
| 18 | Which NIST control protects data in transit? | 2 NIST/CP-9.txt | — | 5 W NIST/SC-28.txt | empty |
| 19 | Where does NIST cover antivirus at network boundaries? | — | — | 9 W NIST/SC-28.txt | empty |
| 20 | What NIST control addresses tampering with logs? | — | — | 1 W NIST/AU-9.txt | empty |
| 21 | Where do employees forward suspected phishing emails? | — | — | 3 W Ops/Warehouse.docx | empty |
| 22 | Who can grant a BYOD exception? | — | — | miss W Ops/Mobility.html | empty |
| 23 | How do we handle a lost MFA token? | — | — | miss W NIST/IA-5.txt | empty |
| 24 | Which tool handles credential rotation for bots? | — | — | miss W NIST/RA-5.txt | empty |
| 25 | What powers the NIST fire suppression equipment if normal power fails? | — | — | 1 W NIST/PE-13.txt | empty |
| 26 | What state must the system return to under NIST recovery and reconstitution? | — | — | 1 W NIST/CP-10.txt | empty |
| 27 | Who receives reports of suspected incidents under NIST? | — | — | 1 W NIST/IR-6.txt | empty |
| 28 | How many days do we keep loading dock camera footage? | — | — | 1 W Ops/Video.pdf | empty |
| 29 | What is the deadline for returning a borrowed projector? | — | — | 1 W Ops/Equipment.txt | empty |
| 30 | How many failed PIN entries freeze a cafeteria card? | — | — | 1 W Ops/Dining.html | empty |
| 31 | Which room holds the emergency radio batteries? | — | — | — | empty |
| 32 | How often do we reconcile the software license register? | — | — | — | empty |
| 33 | What is the exact numeric NIST time limit for disabling a terminated user's access? | false hit NIST/PS-4.txt | false hit NIST/PS-4.txt | false hit W NIST/PS-4.txt | — |
| 34 | Who pays for a stolen travel laptop? | false hit Ops/Travel.md | false hit Ops/Travel.md | false hit W Ops/Travel.md | — |
| 35 | What is the cafeteria card replacement fee? | false hit Ops/Dining.html | false hit Ops/Dining.html | false hit W Ops/Dining.html | — |
| 36 | Which vendor manufactures our loading dock cameras? | false hit Ops/Video.pdf | false hit Ops/Video.pdf | false hit W Ops/Video.pdf | — |
| 37 | How many hours of paid parental leave are offered? | false hit W Ops/Endpoints.txt → — | false hit W Ops/Endpoints.txt | false hit W Ops/Custody.md | — |
| 38 | What is the warehouse flood insurance deductible? | false hit Ops/Warehouse.docx | false hit Ops/Warehouse.docx | false hit W Ops/Warehouse.docx | — |
| 39 | What is the escalation phone number for the service desk? | false hit Ops/Reception.pdf | false hit Ops/Reception.pdf | false hit W Ops/Factors.md | — |
| 40 | What is the exact mandatory NIST backup frequency in days? | false hit NIST/CP-9.txt | false hit NIST/CP-9.txt | false hit W NIST/CP-9.txt | — |
