// Runs all-MiniLM-L6-v2 (a BERT sentence encoder) natively: no runtime, no network.
#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "simd.hpp"

namespace vs {

using Digest = std::array<uint8_t, 32>;

class WordPiece {
public:
    void setVocab(std::vector<std::string> words);
    std::vector<int32_t> tokenize(std::string_view text) const;  // without [CLS]/[SEP]
    int32_t cls() const { return cls_; }
    int32_t sep() const { return sep_; }

private:
    void addWord(const std::string& word, std::vector<int32_t>& out) const;
    int32_t find(std::string_view s) const;

    std::vector<std::string> words_;
    std::unordered_map<std::string_view, int32_t> ids_;  // views into words_
    int32_t cls_ = 0, sep_ = 0, unk_ = 0;
};

class Embedder {
public:
    explicit Embedder(const std::filesystem::path& modelFile);
    Embedder(const Embedder&) = delete;
    Embedder& operator=(const Embedder&) = delete;

    size_t dim() const { return hidden_; }
    size_t maxTokens() const { return maxSeq_; }
    const Digest& digest() const { return digest_; }  // identifies the exact weights and vocabulary
    const WordPiece& tokenizer() const { return tok_; }

    // Unit-length sentence embedding. Input beyond maxTokens() is truncated. Thread-safe.
    // Each text is embedded alone, so its vector never depends on other documents.
    std::vector<float> embed(std::string_view text) const;

private:
    struct Dense {
        simd::PackedMatrix w;
        std::vector<float> b;
    };
    struct Norm {
        std::vector<float> scale, shift;
    };
    struct Layer {
        Dense q, k, v, attnOut, up, down;
        Norm attnNorm, outNorm;
    };
    void apply(const Dense& d, const float* x, size_t rows, float* out) const;
    void normalize(const Norm& n, float* x, size_t rows) const;

    size_t vocab_ = 0, hidden_ = 0, heads_ = 0, ffn_ = 0, maxPos_ = 0, maxSeq_ = 0;
    WordPiece tok_;
    std::vector<float> wordEmb_, posEmb_, typeEmb_;
    Norm embNorm_;
    std::vector<Layer> layers_;
    Digest digest_{};
};

}  // namespace vs
