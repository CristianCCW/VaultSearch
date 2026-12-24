#include <cmath>

#include "helpers.hpp"

TEST_SUITE_BEGIN("embedder");

// The golden files were produced by the reference tokenizer and ONNX Runtime.
static nlohmann::json golden(const fs::path& modelFile) {
    return nlohmann::json::parse(readTextFile(kRoot / "tests/golden" / modelFile.stem().concat(".json")));
}
static const char* const kModels[] = {"models/arctic-embed-xs.vsm", "models/minilm-l6-v2.vsm"};

TEST_CASE("tokenizer and embeddings match the reference implementation") {
    for (const char* file : kModels) {
        Encoder enc(kRoot / file);
        for (auto& c : golden(file)) {
            const std::string text = c["text"];
            CAPTURE(text);
            auto ids = enc.tokenizer().tokenize(text);
            if (ids.size() > 254) ids.resize(254);
            ids.insert(ids.begin(), enc.tokenizer().cls());
            ids.push_back(enc.tokenizer().sep());
            CHECK(ids == c["ids"].get<std::vector<int32_t>>());
            auto got = enc.embed(text);
            auto want = c["embedding"].get<std::vector<float>>();
            REQUIRE(got.size() == want.size());
            CHECK(simd::dot(got.data(), want.data(), got.size()) > 0.9999f);
            CHECK(std::abs(simd::dot(got.data(), got.data(), got.size()) - 1) < 1e-5f);
        }
    }
}

TEST_CASE("one dot product gives the average of the encoders' similarities") {
    const char *q = "who can see my salary", *p = "Payroll data is limited to the finance team.";
    double want = 0;
    for (auto& e : model()->encoders()) {
        auto a = e->embedQuery(q), b = e->embed(p);
        want += (simd::dot(a.data(), b.data(), a.size()) - e->cosineFloor()) / (1 - e->cosineFloor()) / 2;
    }
    auto a = model()->embedQuery(q), b = model()->embed(p);
    CHECK(model()->relevance(simd::dot(a.data(), b.data(), a.size())) == doctest::Approx(want).epsilon(1e-4));
}

TEST_CASE("sharing one embedding between threads changes nothing") {
    for (unsigned n : {2u, 3u, 7u, 16u}) {
        ThreadPool pool(n);
        for (const char* s : {"a", "Terminate access when an employee leaves the company"})
            CHECK(model()->embedQuery(s) == model()->embedQuery(s, &pool));
    }
}

TEST_CASE("portable and AVX2 code paths agree") {
    const std::string s = "Terminate access when an employee leaves the company";
    auto fast = model()->embed(s);
    simd::forceScalar(true);
    auto slow = model()->embed(s);
    simd::forceScalar(false);
    CHECK(simd::dot(fast.data(), slow.data(), fast.size()) > 1.9999f);
}

TEST_CASE("shipped vectors match the model, and only that model") {
    auto cache = VectorCache::load(kRoot / "data/demo.vectors", *model());
    auto docs = loadJsonl(kRoot / "data/internal/internal.jsonl");
    for (size_t i = 0; i < docs.size(); i += 10) {
        auto fresh = embedDocument(docs[i], *model()), cached = embedDocument(docs[i], *model(), &cache);
        CHECK(simd::dot(fresh.vectors.data(), cached.vectors.data(), model()->dim()) > 1.9999f);
    }
    CHECK(cache.find("something else") == nullptr);
    TempDir t;
    Bytes b = readFile(kRoot / "data/demo.vectors");
    b[10] ^= 1;
    writeFileAtomic(t.path / "x", b);
    CHECK_THROWS_AS(VectorCache::load(t.path / "x", *model()), Error);
    b[10] ^= 1;
    b.resize(b.size() - 5);
    writeFileAtomic(t.path / "x", b);
    CHECK_THROWS_AS(VectorCache::load(t.path / "x", *model()), Error);
}

TEST_CASE("empty text and damaged model files are handled") {
    CHECK(model()->embed("").size() == 768);
    TempDir t;
    Bytes b = readFile(kRoot / "models/minilm-l6-v2.vsm");
    writeFileAtomic(t.path / "short", std::span(b).first(b.size() / 2));
    CHECK_THROWS_AS(Embedder(t.path / "short"), Error);
    b[0] ^= 1;
    writeFileAtomic(t.path / "magic", std::span(b).first(1000));
    CHECK_THROWS_AS(Embedder(t.path / "magic"), Error);
}
TEST_SUITE_END();
