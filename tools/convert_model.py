#!/usr/bin/env python3
"""Convert a BERT-style sentence encoder into VaultSearch's model file, with golden vectors.

Requires: pip install numpy safetensors "tokenizers<1"
Usage:    convert_model.py <leaf-ir|leaf-mt> <dir> <out.vsm> <golden.json>

leaf-ir   https://huggingface.co/MongoDB/mdbr-leaf-ir (Apache-2.0)
          model.safetensors  sha256 82691b5531ec8323546aa2246f8a5de073aff3bd0d7d98bec0619d2e51ee1297
          2_Dense/model.safetensors  sha256 b3e7c0e1ef65e39a5ef1ca3bc5e4aef5feafb6e204bd161503145ed062f12c69
leaf-mt   https://huggingface.co/MongoDB/mdbr-leaf-mt (Apache-2.0)
          model.safetensors  sha256 08a4fce05c16baee8b6ca143d1ae11535ababb05412f506e7a89a8b56916a6a5
          2_Dense/model.safetensors  sha256 dfe95933b75110ca0c1650dc0a78f06d0a05a028892ac74ffc5aa3644283f16f
The directory also needs config.json and tokenizer.json.

The converted files are checked in, so this is only needed to change models.
Layout (little endian): "VSMODEL4", 7 x u32 config, u32 projected size,
f32 cosine floor, u32 length + query prefix, vocab, then the tensors in a fixed order. Matrices
have 8-bit weights: one float32 scale per output (or table row), then the codes. Everything else
is float32, the projection included. The file is cut into parts of PART bytes.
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

    def embed(self, ids):
        t, n, heads = self.t, len(ids), self.cfg["num_attention_heads"]
        x = t["embeddings.word_embeddings.weight"][ids] + t["embeddings.position_embeddings.weight"][:n]
        x = self.norm(x + t["embeddings.token_type_embeddings.weight"][0], "embeddings.LayerNorm")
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
        v = x.mean(0)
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


def main(name, src, out, golden):
    prefix, floor = MODELS[name]
    src = Path(src)
    cfg = json.loads((src / "config.json").read_text())
    spec = json.loads((src / "tokenizer.json").read_text(encoding="utf-8"))
    spec["padding"] = spec["truncation"] = None
    vocab = sorted(spec["model"]["vocab"], key=spec["model"]["vocab"].get)
    assert len(vocab) == cfg["vocab_size"]

    # Matrices are stored for products with row vectors: inputs x outputs.
    weights = {k.removeprefix("bert."): v.astype(np.float32) for k, v in load_file(src / "model.safetensors").items()}
    weights = {k: v.T if v.ndim == 2 and "embeddings" not in k else v for k, v in weights.items()}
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
        f.write(b"VSMODEL4")
        f.write(struct.pack("<7I", cfg["vocab_size"], cfg["hidden_size"], cfg["num_hidden_layers"],
                            cfg["num_attention_heads"], cfg["intermediate_size"],
                            cfg["max_position_embeddings"], MAX_TOKENS))
        f.write(struct.pack("<If", DIMENSIONS, floor))
        f.write(struct.pack("<I", len(prefix)) + prefix.encode())
        for w in vocab:
            b = w.encode()
            f.write(struct.pack("<H", len(b)) + b)
        for n, axis in order:
            t = weights[n]
            if axis is None:
                f.write((t[0] if t.ndim == 2 else t).astype("<f4").tobytes())
            else:
                scale, codes = quantize(t, axis)
                f.write(scale.astype("<f4").tobytes() + codes.tobytes())
        for t in projection:
            f.write(t.astype("<f4").tobytes())
        data = f.getvalue()
    for i in range(0, len(data), PART):
        Path(str(out) + (f".{i // PART + 1}" if i else "")).write_bytes(data[i:i + PART])

    tok = Tokenizer.from_str(json.dumps(spec))
    reference, original = Reference(cfg, weights, projection), Reference(cfg, weights, projection, rounded=False)
    cases = []
    for s in SENTENCES:
        ids = tok.encode(s).ids
        if len(ids) > MAX_TOKENS:
            ids = ids[:MAX_TOKENS - 1] + ids[-1:]
        v = reference.embed(ids)
        print(f"{v @ original.embed(ids):.4f}  {s[:60]!r}")  # what the rounding costs
        cases.append({"text": s, "ids": ids, "embedding": [round(float(x), 6) for x in v]})
    Path(golden).write_text(json.dumps(cases, ensure_ascii=False), encoding="utf-8")


if __name__ == "__main__":
    main(*sys.argv[1:5])
