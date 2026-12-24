#include <cmath>

#include "helpers.hpp"

TEST_SUITE_BEGIN("embedder");

// tests/golden/embeddings.json was produced by the reference tokenizer and ONNX Runtime.
static const nlohmann::json& golden() {
    static const auto j = nlohmann::json::parse(readTextFile(kRoot / "tests/golden/embeddings.json"));
    return j;
}

TEST_CASE("tokenizer matches the reference implementation") {
    for (auto& c : golden()) {
        auto ids = model()->tokenizer().tokenize(c["text"].get<std::string>());
        if (ids.size() > 254) ids.resize(254);
        ids.insert(ids.begin(), model()->tokenizer().cls());
        ids.push_back(model()->tokenizer().sep());
        CHECK_MESSAGE(ids == c["ids"].get<std::vector<int32_t>>(), c["text"].get<std::string>());
    }
}

TEST_CASE("embeddings match ONNX Runtime") {
    for (auto& c : golden()) {
        auto got = model()->embed(c["text"].get<std::string>());
        auto want = c["embedding"].get<std::vector<float>>();
        REQUIRE(got.size() == want.size());
        CHECK(simd::dot(got.data(), want.data(), got.size()) > 0.9999f);
        CHECK(std::abs(simd::dot(got.data(), got.data(), got.size()) - 1) < 1e-5f);
    }
}

TEST_CASE("portable and AVX2 code paths agree") {
    const std::string s = "Terminate access when an employee leaves the company";
    auto fast = model()->embed(s);
    simd::forceScalar(true);
    auto slow = model()->embed(s);
    simd::forceScalar(false);
    CHECK(simd::dot(fast.data(), slow.data(), fast.size()) > 0.99999f);
}

TEST_CASE("empty text and damaged model files are handled") {
    CHECK(model()->embed("").size() == 384);
    TempDir t;
    Bytes b = readFile(kRoot / "models/minilm-l6-v2.vsm");
    writeFileAtomic(t.path / "short", std::span(b).first(b.size() / 2));
    CHECK_THROWS_AS(Embedder(t.path / "short"), Error);
    b[0] ^= 1;
    writeFileAtomic(t.path / "magic", std::span(b).first(1000));
    CHECK_THROWS_AS(Embedder(t.path / "magic"), Error);
}
TEST_SUITE_END();
