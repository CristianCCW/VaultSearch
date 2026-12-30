#!/usr/bin/env python3
"""Convert a BERT-style sentence encoder into VaultSearch's model file, with golden vectors.

Requires: pip install numpy safetensors "tokenizers<1"
Usage:    convert_model.py <leaf-ir|leaf-mt|second-look|answer> <dir> <out> <golden.json>

leaf-ir   https://huggingface.co/MongoDB/mdbr-leaf-ir (Apache-2.0)
          model.safetensors  sha256 82691b5531ec8323546aa2246f8a5de073aff3bd0d7d98bec0619d2e51ee1297
          2_Dense/model.safetensors  sha256 b3e7c0e1ef65e39a5ef1ca3bc5e4aef5feafb6e204bd161503145ed062f12c69
leaf-mt   https://huggingface.co/MongoDB/mdbr-leaf-mt (Apache-2.0)
          model.safetensors  sha256 08a4fce05c16baee8b6ca143d1ae11535ababb05412f506e7a89a8b56916a6a5
          2_Dense/model.safetensors  sha256 dfe95933b75110ca0c1650dc0a78f06d0a05a028892ac74ffc5aa3644283f16f
second-look  https://huggingface.co/cross-encoder/ms-marco-MiniLM-L6-v2 (Apache-2.0)
          model.safetensors  sha256 821d1aa69520101d6e0737f78a042ae25b19e5cb9160701909d10434f4aeb0ae
answer    https://huggingface.co/deepset/minilm-uncased-squad2 (CC BY 4.0), revision 934656cdda79824eabf503ed56e15c01ddbdbe3f
          model.safetensors  sha256 240478c7251d5e55be35feb47177054b960259b9328af662ea3cee87ce9755a6
The directory also needs config.json and tokenizer.json, or vocab.txt for answer.

The converted files are checked in, so this is only needed to change models.
Layout (little endian): "VSMODEL4", 7 x u32 config, u32 projected size,
f32 cosine floor, u32 length + query prefix, vocab, then the tensors in a fixed order. Matrices
have 8-bit weights: one float32 scale per output (or table row), then the codes. Everything else
is float32, the projection included. The file is cut into parts of PART bytes.
second-look reads two texts at once. Its file starts with "VSPAIR01", has no projected size, floor
or prefix, two token types, and ends with the pooler and the classifier instead of the projection.
answer starts with "VSSPAN01" and ends with a weight vector and a shift for the first word of an
answer, then the same for its last word.
"""
import io
import json
import math
import struct
import sys
from pathlib import Path

import numpy as np
from safetensors.numpy import load_file
from tokenizers import Tokenizer

# Query prefix, and roughly the median cosine between a question and an unrelated passage.
PREFIX = "Represent this sentence for searching relevant passages: "
MODELS = {"leaf-ir": (PREFIX, 0.172), "leaf-mt": (PREFIX, 0.443)}
# Both were trained so that the first part of a vector works alone. On the older
# questions 512 numbers per model searched as well as all 768 or 1,024, with less memory and time.
DIMENSIONS = 512
PART = 50_000_000
MAX_TOKENS = 256
PAIR_TOKENS = 96  # longer inputs did not rank better
ANSWER_TOKENS = 384  # as in its training


def quantize(a, axis):
    scale = np.abs(a).max(axis=axis, keepdims=True).astype(np.float32) / 127
    scale[scale == 0] = 1
    return scale, np.round(a / scale).astype(np.int8)


def round_rows(x):
    """What the engine does to the inputs of a matrix product: 7 bits per value, per row."""
    lo, hi = np.minimum(x.min(1, keepdims=True), 0), np.maximum(x.max(1, keepdims=True), 0)
    step = np.where(hi > lo, (hi - lo) / 127, 1).astype(np.float32)
    zero = np.rint(-lo / step)
    return step * (np.clip(np.rint(x / step) + zero, 0, 127) - zero)


class Reference:
    """A plain NumPy BERT. With `rounded` it uses the numbers the engine uses, so that any
    difference between the two is a bug, not rounding."""

    def __init__(self, cfg, tensors, projection, rounded=True):
        self.cfg, self.projection, self.rounded = cfg, projection, rounded
        self.t = tensors
        if rounded:
            self.t = {}
            for n, a in tensors.items():
                if a.ndim == 2 and "token_type" not in n:
                    scale, codes = quantize(a, 1 if "embeddings" in n else 0)
                    a = scale * codes.astype(np.float32)
                self.t[n] = a

    def dense(self, x, name):
        return (round_rows(x) if self.rounded else x) @ self.t[name + ".weight"] + self.t[name + ".bias"]

    def norm(self, x, name):
        x = (x - x.mean(1, keepdims=True)) / np.sqrt(x.var(1, keepdims=True) + 1e-12)
        return x * self.t[name + ".weight"] + self.t[name + ".bias"]

    def run(self, ids, second):
        t, n, heads = self.t, len(ids), self.cfg["num_attention_heads"]
        x = t["embeddings.word_embeddings.weight"][ids] + t["embeddings.position_embeddings.weight"][:n]
        x = self.norm(x + t["embeddings.token_type_embeddings.weight"][(np.arange(n) >= second).astype(int)], "embeddings.LayerNorm")
        split = lambda a: a.reshape(n, heads, -1).transpose(1, 0, 2)
        for i in range(self.cfg["num_hidden_layers"]):
            p = f"encoder.layer.{i}."
            q, k, v = (split(self.dense(x, p + "attention.self." + a)) for a in ("query", "key", "value"))
            a = q @ k.transpose(0, 2, 1) / math.sqrt(q.shape[-1])
            a = np.exp(a - a.max(-1, keepdims=True))
            c = (a / a.sum(-1, keepdims=True) @ v).transpose(1, 0, 2).reshape(n, -1)
            x = self.norm(x + self.dense(c, p + "attention.output.dense"), p + "attention.output.LayerNorm")
            h = self.dense(x, p + "intermediate.dense")
            h = (0.5 * h * (1 + np.vectorize(math.erf)(h / math.sqrt(2)))).astype(np.float32)
            x = self.norm(x + self.dense(h, p + "output.dense"), p + "output.LayerNorm")
        return x

    def answers(self, ids, second):
        (pool, pool_shift), (head, head_shift) = self.projection
        return 1 / (1 + np.exp(-(np.tanh(self.run(ids, second)[0] @ pool + pool_shift) @ head + head_shift)))

    def spans(self, ids, second):
        """The best first and last token of an answer, and how much better they fit than no answer."""
        x = self.run(ids, second)
        a, b = (x @ head + shift for head, shift in self.projection)
        scores = [(a[i] + b[j], i, j) for i in range(second, len(ids) - 1) for j in range(i, min(i + 30, len(ids) - 1))]
        top, i, j = max(scores, key=lambda s: s[0])
        return i - second, j - second, float(top - a[0] - b[0])

    def embed(self, ids):
        v = self.run(ids, len(ids)).mean(0)
        v = v @ self.projection[0] + self.projection[1]
        return v / np.linalg.norm(v)


SENTENCES = [
    "hello world",
    "Limit unsuccessful logon attempts and lock the account.",
    "AC-2(1) Account Management | Automated System Account Management",
    "How do we stop former employees from getting into our systems?",
    "Café Zürich naïve résumé — “quoted” text… 100% ünïcödé",
    "漢字 and русский текст, ελληνικά",
    "supercalifragilisticexpialidocious antidisestablishmentarianism",
    "tabs\tand\nnewlines  and   spaces\u00a0nbsp",
    "a",
    "!!! ??? ...",
    "한국어 텍스트",
    "x" * 150,
    "İstanbul ĐÀ NẴNG ﬁancé ½",
    "control\u200bzero width \ufffd replacement",
    " ".join(["The organization reviews and updates the audit events annually."] * 40),
]


PAIRS = [
    ("how long do I keep tax records", "Keep tax and accounting records for seven years."),
    ("how long do I keep tax records", "Fire extinguishers are beside every stairwell."),
    ("who can help me when my laptop is broken", "Getting Help from the Service Desk. Open a ticket in the portal."),
    ("", "a"),
    ("a", ""),
    ("why " * 100, "Because the text goes on and on. " * 40),
]


LAPTOPS = "Laptops are kept in the cabinet. Ms. Ørsted, the facilities manager, hands them out for up to 14 days. A lost one costs 1,250 €."
ANSWERS = [
    ("Who hands out laptops?", LAPTOPS),
    ("How long can I keep a laptop?", LAPTOPS),
    ("What does a lost laptop cost?", LAPTOPS),
    ("Who repairs the elevator?", LAPTOPS),
    ("When was the cabinet bought?", LAPTOPS),
    ("how " * 100, "Slowly. " * 200),
]


def main(name, src, out, golden):
    pair, answer = name == "second-look", name == "answer"
    prefix, floor = MODELS.get(name, (None, None))
    src = Path(src)
    cfg = json.loads((src / "config.json").read_text())
    if answer:
        from tokenizers import BertWordPieceTokenizer
        spec = json.loads(BertWordPieceTokenizer(str(src / "vocab.txt"), lowercase=True).to_str())
    else:
        spec = json.loads((src / "tokenizer.json").read_text(encoding="utf-8"))
    spec["padding"] = spec["truncation"] = None
    vocab = sorted(spec["model"]["vocab"], key=spec["model"]["vocab"].get)
    assert len(vocab) == cfg["vocab_size"]

    # Matrices are stored for products with row vectors: inputs x outputs.
    weights = {k.removeprefix("bert."): v.astype(np.float32) for k, v in load_file(src / "model.safetensors").items()}
    weights = {k: v.T if v.ndim == 2 and "embeddings" not in k else v for k, v in weights.items()}
    if answer:
        projection = tuple((weights["qa_outputs.weight"][:, i], weights["qa_outputs.bias"][i:i + 1]) for i in (0, 1))
    elif pair:
        projection = ((weights["pooler.dense.weight"], weights["pooler.dense.bias"]),
                      (weights["classifier.weight"][:, 0], weights["classifier.bias"]))
    else:
        d = load_file(src / "2_Dense/model.safetensors")
        matrix = d["linear.weight"].astype(np.float32).T[:, :DIMENSIONS]
        shift = d.get("linear.bias", np.zeros(DIMENSIONS)).astype(np.float32)[:DIMENSIONS]
        projection = matrix, shift

    order = [("embeddings." + n, axis) for n, axis in (("word_embeddings.weight", 1), ("position_embeddings.weight", 1),
             ("token_type_embeddings.weight", None), ("LayerNorm.weight", None), ("LayerNorm.bias", None))]
    for i in range(cfg["num_hidden_layers"]):
        for part, norm in (("attention.self.query", False), ("attention.self.key", False), ("attention.self.value", False),
                           ("attention.output.dense", False), ("attention.output.LayerNorm", True),
                           ("intermediate.dense", False), ("output.dense", False), ("output.LayerNorm", True)):
            p = f"encoder.layer.{i}.{part}"
            order += [(p + ".weight", None if norm else 0), (p + ".bias", None)]

    with io.BytesIO() as f:
        f.write(b"VSPAIR01" if pair else b"VSSPAN01" if answer else b"VSMODEL4")
        f.write(struct.pack("<7I", cfg["vocab_size"], cfg["hidden_size"], cfg["num_hidden_layers"],
                            cfg["num_attention_heads"], cfg["intermediate_size"],
                            cfg["max_position_embeddings"], PAIR_TOKENS if pair else ANSWER_TOKENS if answer else MAX_TOKENS))
        if not pair and not answer:
            f.write(struct.pack("<If", DIMENSIONS, floor))
            f.write(struct.pack("<I", len(prefix)) + prefix.encode())
        for w in vocab:
            b = w.encode()
            f.write(struct.pack("<H", len(b)) + b)
        for n, axis in order:
            t = weights[n]
            if axis is None:
                f.write((t[0] if t.ndim == 2 and not pair and not answer else t).astype("<f4").tobytes())
            else:
                scale, codes = quantize(t, axis)
                f.write(scale.astype("<f4").tobytes() + codes.tobytes())
        for t in sum(projection, ()) if pair or answer else projection:
            f.write(t.astype("<f4").tobytes())
        data = f.getvalue()
    for i in range(0, len(data), PART):
        Path(str(out) + (f".{i // PART + 1}" if i else "")).write_bytes(data[i:i + PART])

    tok = Tokenizer.from_str(json.dumps(spec))
    reference, original = Reference(cfg, weights, projection), Reference(cfg, weights, projection, rounded=False)
    cases = []
    for question, text in PAIRS if pair else ():
        a, b = tok.encode(question, add_special_tokens=False).ids, tok.encode(text, add_special_tokens=False).ids
        a = a[:PAIR_TOKENS // 2]
        cls, sep = tok.token_to_id("[CLS]"), tok.token_to_id("[SEP]")
        ids = [cls] + a + [sep] + b[:PAIR_TOKENS - 3 - len(a)] + [sep]
        v = float(np.ravel(reference.answers(ids, len(a) + 2))[0])
        print(f"{v:.4f} {float(np.ravel(original.answers(ids, len(a) + 2))[0]):.4f}  {question[:60]!r}")
        cases.append({"question": question, "text": text, "answers": round(v, 6)})
    for question, text in ANSWERS if answer else ():
        a, whole = tok.encode(question, add_special_tokens=False).ids[:64], tok.encode(text, add_special_tokens=False)
        cls, sep = tok.token_to_id("[CLS]"), tok.token_to_id("[SEP]")
        ids = [cls] + a + [sep] + whole.ids[:ANSWER_TOKENS - 3 - len(a)] + [sep]
        i, j, margin = reference.spans(ids, len(a) + 2)
        i2, j2, unrounded = original.spans(ids, len(a) + 2)
        words = lambda x, y: text[whole.offsets[x][0]:whole.offsets[y][1]]
        print(f"{margin:.2f} {unrounded:.2f}  {question[:60]!r}: {words(i, j)[:60]!r} {words(i2, j2)[:60]!r}")
        cases.append({"question": question, "text": text, "answer": words(i, j), "margin": round(margin, 4)})
    for s in () if pair or answer else SENTENCES:
        ids = tok.encode(s).ids
        if len(ids) > MAX_TOKENS:
            ids = ids[:MAX_TOKENS - 1] + ids[-1:]
        v = reference.embed(ids)
        print(f"{v @ original.embed(ids):.4f}  {s[:60]!r}")  # what the rounding costs
        cases.append({"text": s, "ids": ids, "embedding": [round(float(x), 6) for x in v]})
    Path(golden).write_text(json.dumps(cases, ensure_ascii=False), encoding="utf-8")


if __name__ == "__main__":
    main(*sys.argv[1:5])
