# What separate statistics cost with many access rules

VaultSearch keeps one small index for each distinct access rule and combines the statistics of those a person may read, at the moment of
the question. That is why hidden documents have no influence. The usual objection: a company has thousands of rules, so a search
would have to visit thousands of indexes.

Measured with 100,000 documents on a laptop, 4 threads. The documents are spread evenly over the rules, which is the hard case. One
person may read half of all rules, another only ten. Milliseconds per search, median and 99th percentile, keywords and meaning together:

| Access rules | Person who may read half | Person with ten rules | Keyword index in memory |
| ---: | ---: | ---: | ---: |
| *Usual design: one shared index, filtered afterwards* | *7.6 and 10.9* | *7.6 and 11.8* | *100 MB* |
| 2 | 3.2 and 5.7 | 3.2 and 4.7 | 102 MB |
| 10 | 3.1 and 5.5 | 3.1 and 5.0 | 109 MB |
| 100 | 3.3 and 4.4 | 1.0 and 2.2 | 158 MB |
| 1,000 | 4.1 and 7.4 | 0.3 and 0.5 | 227 MB |
| 10,000 | 8.3 and 12.6 | 0.2 and 0.7 | 322 MB |
| 100,000 (each document its own) | 44 and 50 | 0.2 and 0.2 | 408 MB |

```sh
vaultsearch bench --rules          # one minute, needs 2 GB of memory
```

## What this says

- **Up to 1,000 rules the split costs almost nothing.** It is faster than one shared index, because documents that a person may not read are not searched.
- **At 10,000 rules, someone who may read 5,000 of them waits as long as with a shared index.** Someone with ten rules waits a fraction of a millisecond.
- **The price is memory.** Every index has its own word list, so the keyword part grows to about three times its size at 10,000 rules. The vectors,
  512 MB here, do not grow.
- **The worst case is a person who may read 50,000 separate rules.** About half of those 44 ms go to the access decision for each rule.
- Building the index takes the same six seconds in all cases.

The ranking is not affected. Word counts, document counts and lengths are added up over everything the person may read, so the scores are, bit for bit,
those of a single index of exactly these documents. A test checks that with 6,000 documents under more than 4,000 random rules.

## What was slow, and why

Before this measurement, the program looked up each word three times in every index, one index after the other, and asked the access question for
every rule in the vault. At 10,000 rules a search took 22.6 ms, at 100,000 it took 121 ms, and the person with ten rules paid 12 ms for rules that had nothing to
do with them. Now each word is looked up once, small indexes are handled in bundles on all threads, and a list of rules by role leaves out the
rest. 3,840 answers of the demo were compared between both versions: identical.

## Limits of the measurement

The texts are random words with a natural distribution and the vectors are random clusters, so only time and memory mean anything here. Vectors have 1,024
numbers. The time for the language models is not included; it does not depend on the rules. Rules of real companies vary in size, and a few large ones are faster than
the same number of documents spread evenly. [Raw figures](rules-benchmark.json).
