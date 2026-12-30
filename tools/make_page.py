"""python tools/make_page.py: writes docs/index.html from docs/page.template.html, the invented documents and docs/leak-attack.json."""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
docs = []
for line in open(ROOT / "data/internal/internal.jsonl", encoding="utf8"):
    if line.strip():
        d = json.loads(line)
        docs.append([d["title"], d["text"], int("contractor" in d["roles"] and "contractor" not in d.get("deny_roles", []))])
shared, separate = (json.loads((ROOT / "docs/leak-attack.json").read_text())[k] for k in ("one index, results filtered", "separate index per reader"))
label = {"only in hidden documents": "Only in hidden documents", "in hidden and visible documents": "In hidden and visible documents", "in no hidden document": "In no hidden document"}
rows = "".join(f"<tr><td>{label[k]}</td><td>{shared[k]['said_hidden']} of {shared[k]['words']} reported</td><td>{separate[k]['said_hidden']} of {separate[k]['words']} reported</td></tr>\n" for k in label)
page = (ROOT / "docs/page.template.html").read_text(encoding="utf8")
page = page.replace("@@ROWS@@", rows).replace("@@DOCS@@", json.dumps(docs, ensure_ascii=False).replace("<", "\\u003c"))
(ROOT / "docs/index.html").write_text(page, encoding="utf8", newline="\n")
