#!/usr/bin/env python3
"""Convert a BERT-style sentence encoder (ONNX export) into VaultSearch's model file, with golden vectors.

Requires: pip install numpy onnx onnxruntime "tokenizers<1"
Usage:    convert_model.py <arctic|minilm> <dir-with-model.onnx> <out.vsm> <golden.json>

arctic    https://huggingface.co/Snowflake/snowflake-arctic-embed-xs (Apache-2.0), onnx/model.onnx
          sha256 cf2698d30ff05da02c70a088313bad56e5c2f401d734cb24a8390d446111936c
minilm    https://chroma-onnx-models.s3.amazonaws.com/all-MiniLM-L6-v2/onnx.tar.gz (Apache-2.0)
          sha256 913d7300ceae3b2dbc2c50d1de4baacab4be7b9380491c27fab7418616a16ec3
The directory also needs config.json, vocab.txt and tokenizer.json.

The converted files are checked in, so this is only needed to change models.
Layout (little endian): "VSMODEL2", 7 x u32 config, u32 CLS pooling, f32 cosine floor,
u32 length + query prefix, vocab, then float16 tensors in a fixed order.
"""
import json
import struct
import sys
from pathlib import Path

import numpy as np
import onnx
from onnx import numpy_helper

# Query prefix, CLS pooling, and roughly the median cosine between a question and an unrelated passage.
MODELS = {
    "arctic": ("Represent this sentence for searching relevant passages: ", True, 0.45),
    "minilm": ("", False, 0.10),
}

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
    vocab = (src / "vocab.txt").read_text(encoding="utf-8").rstrip("\n").split("\n")
    assert len(vocab) == cfg["vocab_size"]
    graph = onnx.load(str(src / "model.onnx")).graph
    init = {i.name: numpy_helper.to_array(i) for i in graph.initializer}
    dense = {}
    for n in graph.node:
        if n.op_type == "MatMul" and n.input[1] in init:
            dense[n.name.strip("/").removesuffix("/MatMul").replace("/", ".")] = init[n.input[1]]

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

    with open(out, "wb") as f:
        f.write(b"VSMODEL2")
        f.write(struct.pack("<7I", cfg["vocab_size"], cfg["hidden_size"], cfg["num_hidden_layers"],
                            cfg["num_attention_heads"], cfg["intermediate_size"],
                            cfg["max_position_embeddings"], 256))
        f.write(struct.pack("<If", int(cls_pooling), floor))
        f.write(struct.pack("<I", len(prefix)) + prefix.encode())
        for w in vocab:
            b = w.encode()
            f.write(struct.pack("<H", len(b)) + b)
        for t in tensors:
            f.write(t.astype("<f2").tobytes())

    import onnxruntime as ort
    from tokenizers import Tokenizer
    spec = json.loads((src / "tokenizer.json").read_text(encoding="utf-8"))
    spec["padding"] = spec["truncation"] = None
    tok = Tokenizer.from_str(json.dumps(spec))
    sess = ort.InferenceSession(str(src / "model.onnx"))
    cases = []
    for s in SENTENCES:
        ids = tok.encode(s).ids
        if len(ids) > 256:
            ids = ids[:255] + ids[-1:]
        a = np.array([ids], dtype=np.int64)
        h = sess.run(None, {"input_ids": a, "attention_mask": np.ones_like(a),
                            "token_type_ids": np.zeros_like(a)})[0][0]
        v = h[0] if cls_pooling else h.mean(axis=0)
        v /= np.linalg.norm(v)
        cases.append({"text": s, "ids": ids, "embedding": [round(float(x), 6) for x in v]})
    Path(golden).write_text(json.dumps(cases, ensure_ascii=False), encoding="utf-8")


if __name__ == "__main__":
    main(*sys.argv[1:5])
