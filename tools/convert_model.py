#!/usr/bin/env python3
"""Convert a BERT-style sentence encoder (ONNX export) into VaultSearch's model file, with golden vectors.

Requires: pip install numpy onnx onnxruntime "tokenizers<1"
Usage:    convert_model.py <arctic|gte> <dir-with-model.onnx> <out.vsm> <golden.json>

arctic    https://huggingface.co/Snowflake/snowflake-arctic-embed-m-v1.5 (Apache-2.0), onnx/model.onnx
          sha256 bc6f7662487a0796e6f86229c8e5c3ab2f7059e08e0bb2f524125273f72171c4
gte       https://huggingface.co/thenlper/gte-base (MIT), onnx/model.onnx
          sha256 dbfc7a6898c7c95fc53e52aaaf8302b5b2f5e8ec90d0eafa8e3d4acd26abef39
The directory also needs config.json and tokenizer.json.

The converted files are checked in, so this is only needed to change models.
Layout (little endian): "VSMODEL3", 7 x u32 config, u32 CLS pooling, f32 cosine floor,
u32 length + query prefix, vocab, then the tensors in a fixed order. Matrices have 8-bit weights: one float32 scale per output
(or table row), then the codes. Everything else is float32. The file is cut into parts of PART bytes.
"""
import io
import json
import struct
import sys
from pathlib import Path

import numpy as np
import onnx
from onnx import numpy_helper

# Query prefix, CLS pooling, and roughly the median cosine between a question and an unrelated passage.
MODELS = {
    "arctic": ("Represent this sentence for searching relevant passages: ", True, 0.153),
    "gte": ("", False, 0.759),
}
PART = 50_000_000


def quantize(a, axis):
    scale = np.abs(a).max(axis=axis, keepdims=True).astype(np.float32) / 127
    scale[scale == 0] = 1
    return scale, np.round(a / scale).astype(np.int8)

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
    prefix, cls_pooling, floor = MODELS[name]
    src = Path(src)
    cfg = json.loads((src / "config.json").read_text())
    words = json.loads((src / "tokenizer.json").read_text(encoding="utf-8"))["model"]["vocab"]
    vocab = sorted(words, key=words.get)
    assert len(vocab) == cfg["vocab_size"]
    model = onnx.load(str(src / "model.onnx"))
    graph = model.graph
    wrapper = "0.auto_model."  # how some exports wrap the encoder
    init = {i.name.removeprefix(wrapper): numpy_helper.to_array(i) for i in graph.initializer}
    dense = {}
    for n in graph.node:
        if n.op_type == "MatMul" and n.input[1] in init:
            dense[n.name.strip("/").removesuffix("/MatMul").replace("/", ".").removeprefix(wrapper)] = init[n.input[1]]

    tensors = [init["embeddings.word_embeddings.weight"],
               init["embeddings.position_embeddings.weight"],
               init["embeddings.token_type_embeddings.weight"][0],
               init["embeddings.LayerNorm.weight"], init["embeddings.LayerNorm.bias"]]
    for i in range(cfg["num_hidden_layers"]):
        p = f"encoder.layer.{i}."
        for d in ("attention.self.query", "attention.self.key", "attention.self.value", "attention.output.dense"):
            tensors += [dense[p + d], init[p + d + ".bias"]]
        tensors += [init[p + "attention.output.LayerNorm.weight"], init[p + "attention.output.LayerNorm.bias"]]
        for d in ("intermediate.dense", "output.dense"):
            tensors += [dense[p + d], init[p + d + ".bias"]]
        tensors += [init[p + "output.LayerNorm.weight"], init[p + "output.LayerNorm.bias"]]

    with io.BytesIO() as f:
        f.write(b"VSMODEL3")
        f.write(struct.pack("<7I", cfg["vocab_size"], cfg["hidden_size"], cfg["num_hidden_layers"],
                            cfg["num_attention_heads"], cfg["intermediate_size"],
                            cfg["max_position_embeddings"], 256))
        f.write(struct.pack("<If", int(cls_pooling), floor))
        f.write(struct.pack("<I", len(prefix)) + prefix.encode())
        for w in vocab:
            b = w.encode()
            f.write(struct.pack("<H", len(b)) + b)
        for i, t in enumerate(tensors):
            if t.ndim == 1:
                f.write(t.astype("<f4").tobytes())
            else:
                scale, codes = quantize(t, 1 if i < 2 else 0)
                f.write(scale.astype("<f4").tobytes() + codes.tobytes())
        data = f.getvalue()
    for i in range(0, len(data), PART):
        Path(str(out) + (f".{i // PART + 1}" if i else "")).write_bytes(data[i:i + PART])

    import onnxruntime as ort
    from tokenizers import Tokenizer
    spec = json.loads((src / "tokenizer.json").read_text(encoding="utf-8"))
    spec["padding"] = spec["truncation"] = None
    tok = Tokenizer.from_str(json.dumps(spec))
    # The reference runs with the same rounded weights, so that any difference is a bug, not rounding.
    tables = {wrapper + n for n in ("embeddings.word_embeddings.weight", "embeddings.position_embeddings.weight")} | {
        "embeddings.word_embeddings.weight", "embeddings.position_embeddings.weight"}
    matrices = {n.input[1] for n in graph.node if n.op_type == "MatMul"}
    for i in graph.initializer:
        if i.name in tables or (i.name in matrices and len(i.dims) == 2):
            scale, codes = quantize(numpy_helper.to_array(i), 1 if i.name in tables else 0)
            i.CopyFrom(numpy_helper.from_array(scale * codes.astype(np.float32), i.name))
    sess = ort.InferenceSession(model.SerializeToString())
    cases = []
    for s in SENTENCES:
        ids = tok.encode(s).ids
        if len(ids) > 256:
            ids = ids[:255] + ids[-1:]
        a = np.array([ids], dtype=np.int64)
        feed = {"input_ids": a, "attention_mask": np.ones_like(a), "token_type_ids": np.zeros_like(a)}
        h = sess.run(None, {i.name: feed[i.name] for i in sess.get_inputs()})[0][0]
        v = h[0] if cls_pooling else h.mean(axis=0)
        v /= np.linalg.norm(v)
        cases.append({"text": s, "ids": ids, "embedding": [round(float(x), 6) for x in v]})
    Path(golden).write_text(json.dumps(cases, ensure_ascii=False), encoding="utf-8")


if __name__ == "__main__":
    main(*sys.argv[1:5])
