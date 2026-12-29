#!/usr/bin/env python3
"""Downloads public search benchmarks from the BEIR collection, for `vaultsearch eval --beir`.

    python tools/fetch_beir.py [--to beir] [scifact nfcorpus fiqa]

Needs nothing but Python. The revisions are fixed, so everyone measures the same data. The
data sets have their own licences (see their pages) and are not part of this repository.
"""
import argparse
import pathlib
import urllib.request

REVISIONS = {
    "scifact": "cf10ab6856b15b0e670ef8ae5dae4e266c12d035",
    "nfcorpus": "52ac3f19d3449632d9f00aab0ad34a110fc03816",
    "fiqa": "5e59eeb3a7df6b85882112b747008547c21587ea",
}
FILES = {"corpus.jsonl": "corpus.jsonl", "queries.jsonl": "queries.jsonl", "qrels/test.tsv": "test.tsv"}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("names", nargs="*", default=list(REVISIONS), help="data sets (default: all)")
    ap.add_argument("--to", type=pathlib.Path, default=pathlib.Path("beir"))
    a = ap.parse_args()
    for name in a.names:
        if name not in REVISIONS:
            ap.error(f"unknown data set {name}")
        folder = a.to / name
        folder.mkdir(parents=True, exist_ok=True)
        for source, target in FILES.items():
            out = folder / target
            if out.exists():
                continue
            url = f"https://huggingface.co/datasets/mteb/{name}/resolve/{REVISIONS[name]}/{source}"
            print("downloading", out)
            part = out.with_suffix(".part")
            urllib.request.urlretrieve(url, part)
            part.replace(out)


if __name__ == "__main__":
    main()
