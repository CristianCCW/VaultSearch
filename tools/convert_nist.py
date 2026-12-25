#!/usr/bin/env python3
"""Convert NIST's official OSCAL catalogs into VaultSearch JSONL documents.

Input files (public domain) come from https://github.com/usnistgov/oscal-content:
  nist.gov/SP800-53/rev5/json/NIST_SP-800-53_rev5_catalog.json
  nist.gov/SP800-171/rev3/json/NIST_SP800-171_rev3_catalog.json
  nist.gov/SP800-218/ver1/json/NIST_SP800-218_ver1_catalog.json
  nist.gov/CSF/v2.0/json/NIST_CSF_v2.0_catalog.json

Usage: convert_nist.py <dir-with-catalogs> <output.jsonl>

The converted corpus is checked in, so this is only needed to refresh it.
"""
import json
import re
import sys
from pathlib import Path

INSERT = re.compile(r"\{\{\s*insert:\s*param,\s*([^\s}]+)\s*\}\}")


def label(node):
    for p in node.get("props", []):
        if p["name"] == "label" and p.get("class") not in ("sp800-53a", "zero-padded"):
            return p["value"]
    return ""


def is_withdrawn(node):
    return any(p["name"] == "status" and p["value"].lower() == "withdrawn" for p in node.get("props", []))


def param_text(pid, params, depth=0):
    p = params.get(pid)
    if p is None or depth > 4:
        return "[organization-defined value]"
    if "select" in p:
        choices = [fill(c, params, depth + 1) for c in p["select"].get("choice", [])]
        return "[selection: " + "; ".join(choices) + "]"
    return f"[organization-defined {p.get('label', 'value')}]"


def fill(text, params, depth=0):
    text = INSERT.sub(lambda m: param_text(m.group(1), params, depth), text)
    text = re.sub(r"\[([^\]]*)\]\(#[^)]+\)", r"\1", text)  # internal markdown links
    return re.sub(r"\s+", " ", text).replace(" ;", ";").replace(" ,", ",").strip()


def render(part, params, out):
    prose = fill(part.get("prose", ""), params)
    if prose:
        lab = label(part)
        out.append(f"{lab} {prose}".strip())
    for sub in part.get("parts", []):
        render(sub, params, out)


def body(node, params, wanted):
    out = []
    for part in node.get("parts", []):
        if part["name"] in wanted:
            render(part, params, out)
    return "\n".join(out)


def walk(node, path=()):
    for g in node.get("groups", []):
        yield from walk(g, path + (g,))
    for c in node.get("controls", []):
        yield c, path
        yield from walk(c, path + (c,))


def collect_params(cat):
    params = {}

    def rec(n):
        for p in n.get("params", []):
            params[p["id"]] = p
        for k in ("groups", "controls"):
            for c in n.get(k, []):
                rec(c)

    rec(cat)
    return params


def doc(doc_id, title, source, text):
    return {"id": doc_id, "title": title, "source": source,
            "classification": "PUBLIC", "roles": ["*"], "text": text}


def main(src, dst):
    src = Path(src)
    docs = []

    def load(name):
        cat = json.loads((src / name).read_text(encoding="utf-8"))["catalog"]
        return cat, collect_params(cat)

    cat, params = load("NIST_SP-800-53_rev5_catalog.json")
    source = f"NIST SP 800-53 Rev. 5 (release {cat['metadata']['version']})"
    for c, path in walk(cat):
        if is_withdrawn(c):
            continue
        cid, title = label(c), c["title"]
        if path[-1].get("class") != "family":
            title = f"{path[-1]['title']} | {title}"
        text = body(c, params, {"statement", "guidance"})
        docs.append(doc(f"NIST-800-53:{cid}", f"{cid} {title}", source, text))

    cat, params = load("NIST_SP800-171_rev3_catalog.json")
    for c, path in walk(cat):
        text = body(c, params, {"statement", "guidance"})
        if is_withdrawn(c) or not text:
            continue
        cid = c["id"].replace("SP_800_171_", "")
        docs.append(doc(f"NIST-800-171:{cid}", f"{cid} {c['title']}", "NIST SP 800-171 Rev. 3", text))

    cat, params = load("NIST_SP800-218_ver1_catalog.json")
    for g in cat["groups"]:
        for prac in g.get("controls", []) + g.get("groups", []):
            lines = [body(prac, params, {"statement"})]
            for task in prac.get("controls", []):
                if is_withdrawn(task):
                    continue
                lines.append(f"{task['id']} " + body(task, params, {"statement"}))
                lines.append(body(task, params, {"example"}))
            text = "\n".join(x for x in lines if x)
            docs.append(doc(f"NIST-800-218:{prac['id']}", f"{prac['id']} {prac['title']}",
                            "NIST SP 800-218 (SSDF) v1.1", text))

    cat, params = load("NIST_CSF_v2.0_catalog.json")
    for c, path in walk(cat):
        if c.get("class") != "subcategory" or is_withdrawn(c):
            continue
        names = " / ".join(p["title"].title() if p["title"].isupper() else p["title"] for p in path)
        text = body(c, params, {"statement", "guidance", "example"})
        if text:
            docs.append(doc(f"NIST-CSF:{c['id']}", f"{c['id']} {names}",
                            "NIST Cybersecurity Framework 2.0", text))

    ids = [d["id"] for d in docs]
    assert len(ids) == len(set(ids)), "duplicate ids"
    assert all(d["text"] and "{{" not in d["text"] for d in docs)
    summaries = Path(__file__).parent.parent / "data/nist/summaries.txt"  # written for this project, not by NIST
    for line in summaries.read_text(encoding="utf-8").splitlines():
        doc_id, summary = line.split("|", 1)
        next(d for d in docs if d["id"] == doc_id)["summary"] = summary
    with open(dst, "w", encoding="utf-8", newline="\n") as f:
        for d in docs:
            f.write(json.dumps(d, ensure_ascii=False) + "\n")
    print(f"{len(docs)} documents")


if __name__ == "__main__":
    main(*sys.argv[1:3])
