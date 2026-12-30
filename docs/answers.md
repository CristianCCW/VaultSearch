# Naming the answer, and admitting that there is none

A search for "Who repairs the roof?" always finds the passages closest to a roof. Whether one of them says who repairs it is another
matter. VaultSearch Desktop used to call 81% of such passages a strong match although no file held the answer. Now it reads the best five
with a small question-answering model, names the words that answer the question, and says so if there are none.

## The test

1,000 questions of [SQuAD 2.0](https://rajpurkar.github.io/SQuAD-explorer/), written and answered by people unconnected to this project.
Half of them have no answer: their authors wrote them to look as if the article answered them. The articles were cut into files of four
paragraphs and imported as one library, so the program first has to find the right one of 154 files.

Settings were chosen on half of the articles. The code was committed (383369d) and then run once on the other half:

| 500 questions with an answer, 500 without | Before | First run | Now |
| --- | ---: | ---: | ---: |
| **Called a strong match although there is no answer** | 405 | 93 | **93** |
| Wrong passage first, called a strong match | 98 | 43 | **36** |
| Right passage first | 382 | 409 | **438** |
| ... and called a strong match | 345 | 346 | **369** |
| Time per question, median | 48 ms | 185 ms | 185 ms |

```sh
python tools/answers_bench.py test       # downloads 4 MB, takes five minutes
```

For 397 of the 500 questions with an answer the program names one. 356 of these agree with an annotator (one contains the other).

The last column is the same test after the change described under "Names in long files". Its settings were again chosen on the other half,
but the test itself was no longer new.

### What this does not show

- The model was trained on other SQuAD articles with questions of the same kind. Expect less on your own files.
- About one in five questions without an answer still gets a wrong one. "On what lake did troops defend Fort William Henry in winter?"
  gets "Lake George". The passage says that troops attacked the fort in winter, across that lake.
- Right answers in other words are often missed: "How long can former employees retain access?" is not recognised in "credentials
  shall be disabled within four hours". Such results stay first, with the note that no clear answer stands out.
- English only. Yes-or-no questions and plain keywords are judged as before, by similarity and by the kind of fact they need.

## Names in long files

Language models know little about rare names, and a long file has many passages. Whoever typed a name that occurs once got the right file
and then often a passage without the name, under "No good match". Now the words of the question count too when a passage is chosen, a file
with every word of a short query comes before files that are merely similar, and a passage with every word is a strong match.

17 whole articles of the test half, about 29,000 characters each, and names that occur in one place:

| Name typed alone | | Before | Now |
| --- | --- | ---: | ---: |
| 100 single names | right file first | 85 | **94** |
| | name visible in the result | 48 | **93** |
| | strong match | 45 | **100** |
| 60 first and last names | right file first | 53 | **59** |
| | name visible in the result | 38 | **58** |
| | strong match | 30 | **60** |

```sh
python tools/names_bench.py test
```

## On the untidy library

The [60 questions about 300 files](personal-reliability.md) were known by now, so this is a check, not a test.

| | Before | Now |
| --- | ---: | ---: |
| Right file first (40 answerable) | 34 | 37 |
| Wrong first result shown as a strong match | 6 | 1 |
| Right result with a needless warning | 1 | 4 |
| Strong match for a question without an answer (of 20) | 9 | 4 |

## Tables

Language models read sentences better than cells. So each row of a table in Excel, Word, PowerPoint or CSV is stored as one, with the
names of its columns: `Clearwater: Service: Window cleaning, Notice period: 6 weeks, Owner: Joel Park.`

This form was chosen by trying nine on 17 questions about three invented tables (a price list, contracts, staff; three questions had no
answer). Plain cells with lines between them gave 2 answers, this form 10, both without a wrong one. In a long table the model still
took a value from a neighbouring row once. Now, if a question names a row, that row is also read alone, and a value from a row about
something else no longer counts. That gives 13 of 14 answers from the workbook and all 14 from Word, PowerPoint and CSV, none of them
wrong. These are the questions it was developed on, so they show that it works, not how often.

## How it works

- The model is [minilm-uncased-squad2](https://huggingface.co/deepset/minilm-uncased-squad2) by deepset (CC BY 4.0), 12 layers, 34 MB
  after rounding to 8 bits. It runs on the same C++ code as the other three. On the 11,873 questions of the SQuAD 2.0 development set,
  this version scores 76.0 exact and 79.4 F1. Its publisher reports 76.1 and 79.5 for the original
  (`vaultsearch squad beir/squad-dev-v2.0.json`).
- It gives each passage a margin: how much better its best words fit than "there is no answer". A margin above 4 counts as an answer.
  Up to 15 points of margin add 0.02 each to the score, so passages with an answer move up.
- The older check for the kind of fact stays. "Sam Lark" is no answer to "which company?", however sure the model is. An absent name no
  longer counts against a passage if the margin is above 8, since "the city" may stand for "Warsaw".
- If another version of the file gives a different answer, the page shows both and does not choose.
- Nothing is generated. An answer is always a stretch of a file, marked where it stands.
