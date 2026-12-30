// Turns text into vectors with BERT sentence encoders, run natively: no runtime, no network.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "glossary.hpp"
#include "simd.hpp"
#include "threadpool.hpp"

namespace vs {

using Digest = std::array<uint8_t, 32>;
class ByteReader;

class WordPiece {
public:
    void setVocab(std::vector<std::string> words);
    struct Place {
        uint32_t begin, end;
    };
    // Without [CLS]/[SEP]. `places` receives for each token the bytes of the word it belongs to.
    std::vector<int32_t> tokenize(std::string_view text, std::vector<Place>* places = nullptr) const;
    int32_t cls() const { return cls_; }
    int32_t sep() const { return sep_; }

private:
    void addWord(const std::string& word, std::vector<int32_t>& out) const;
    int32_t find(std::string_view s) const;

    std::vector<std::string> words_;
    std::unordered_map<std::string_view, int32_t> ids_;  // views into words_
    int32_t cls_ = 0, sep_ = 0, unk_ = 0;
};

// The part that all models here share: a BERT with 8-bit weights.
class Bert {
public:
    Bert() = default;
    Bert(const Bert&) = delete;
    Bert& operator=(const Bert&) = delete;

    size_t maxTokens() const { return maxSeq_; }
    const WordPiece& tokenizer() const { return tok_; }

protected:
    // Reads the sizes, `rest` (whatever the format stores next), the vocabulary and the weights.
    // `types` is the number of token types: 2 for models that read a pair of texts.
    template <class Rest>
    void load(ByteReader& r, size_t types, const Rest& rest);
    struct Input {
        std::vector<int32_t> ids;
        size_t second;  // tokens from here on have type 1
    };
    // One row of hidden_ numbers per token, text after text, or only for the first token of each
    // text. Texts do not influence each other; together they share the threads better.
    std::vector<float> run(const std::vector<Input>& texts, bool firstOnly, ThreadPool* pool) const;

    size_t hidden_ = 0, maxSeq_ = 0;
    WordPiece tok_;

private:
    struct Dense {
        simd::QuantizedMatrix w;
        std::vector<float> b;
    };
    struct Table {  // 8-bit rows, one scale each
        std::vector<int8_t> codes;
        std::vector<float> scale;
        void addRow(size_t row, std::vector<float>::iterator out, size_t n) const;
    };
    struct Norm {
        std::vector<float> scale, shift;
    };
    struct Layer {
        Dense q, k, v, attnOut, up, down;
        Norm attnNorm, outNorm;
    };
    void apply(const Dense& d, const simd::QuantizedRows& x, float* out) const;
    void normalize(const Norm& n, float* x, size_t rows) const;

    size_t vocab_ = 0, heads_ = 0, ffn_ = 0, maxPos_ = 0;
    Table wordEmb_, posEmb_;
    std::vector<float> typeEmb_;
    Norm embNorm_;
    std::vector<Layer> layers_;
};

// Turns one text into a vector.
class Encoder : public Bert {
public:
    explicit Encoder(const std::filesystem::path& modelFile);

    size_t dim() const { return out_; }
    const Digest& digest() const { return digest_; }  // identifies the exact weights and vocabulary

    // Unit-length sentence embedding. Input beyond maxTokens() is truncated. Thread-safe.
    // Each text is embedded alone, so its vector never depends on other documents.
    // With a pool the work inside one embedding is shared between threads; the result is identical.
    std::vector<float> embed(std::string_view text, ThreadPool* pool = nullptr) const;
    // Questions get the instruction the model was trained with; passages do not.
    std::vector<float> embedQuery(std::string_view question, ThreadPool* pool = nullptr) const;
    // The cosine this model gives to unrelated texts.
    double cosineFloor() const { return cosineFloor_; }

private:
    std::string queryPrefix_;
    float cosineFloor_ = 0;
    size_t out_ = 0;
    simd::PackedMatrix projection_;  // from the hidden size to out_
    std::vector<float> projectionShift_;
    Digest digest_{};
};

// Reads a question and a text together and judges whether the text answers it. More accurate
// than comparing vectors, but it has to run for every pair, so it only sees the best candidates.
class PairModel : public Bert {
public:
    explicit PairModel(const std::filesystem::path& modelFile);
    // For each text, 0 (no) to 1 (yes). A long text is cut at the end, a long question to half the
    // input. A result does not depend on the other texts. Thread-safe.
    std::vector<double> answers(std::string_view question, const std::vector<std::string>& texts, ThreadPool* pool = nullptr) const;

private:
    simd::PackedMatrix pooler_;
    std::vector<float> poolerShift_, head_;
    float headShift_ = 0;
};

// Finds the words in a text that answer a question, or notices that there are none.
class AnswerModel : public Bert {
public:
    explicit AnswerModel(const std::filesystem::path& modelFile);
    struct Answer {
        uint32_t begin = 0, end = 0;  // the words in the text, as a byte range
        double margin = 0;            // how much better they fit than "there is no answer"; negative if worse
    };
    // For each text the best answer in it, which may be a bad one. `skip` bytes at the start of a text, such as a
    // title, are read but give no answer. A result does not depend on the other texts. Thread-safe.
    std::vector<Answer> find(std::string_view question, const std::vector<std::string>& texts, const std::vector<size_t>& skip,
                             ThreadPool* pool = nullptr) const;

private:
    std::vector<float> startHead_, endHead_;
    float startShift_ = 0, endShift_ = 0;
};

// Several encoders used together. Small models make different mistakes, and their average is
// more reliable than either (see README). A passage vector is the encoders' unit vectors side by
// side; a query vector is weighted so that one dot product yields the averaged similarity.
class Embedder {
public:
    // A model file, or a directory whose .vsm files are all used, in name order. A glossary.txt
    // and a second-look.pair in the directory are used as well.
    explicit Embedder(const std::filesystem::path& modelFileOrDirectory);

    size_t dim() const { return dim_; }
    const Digest& digest() const { return digest_; }
    const WordPiece& tokenizer() const { return parts_[0]->tokenizer(); }
    const std::vector<std::unique_ptr<const Encoder>>& encoders() const { return parts_; }

    std::vector<float> embed(std::string_view text) const;
    std::vector<float> embedQuery(std::string_view question, ThreadPool* pool = nullptr) const;
    std::vector<float> embedQuestion(std::string_view question, ThreadPool* pool = nullptr) const;  // each part unit length
    void weigh(std::vector<float>& question) const;  // so that one dot product averages the encoders
    const PairModel* secondLook() const { return secondLook_.get(); }  // may be null
    const AnswerModel* answers() const;                                // may be null; loaded when first asked for
    const Glossary* glossary() const { return glossary_ ? &*glossary_ : nullptr; }
    // Similarity on a 0..1 scale, where 0 means unrelated, from a query-passage dot product.
    double relevance(float dot) const { return std::max(0.0, static_cast<double>(dot) - offset_); }
    void normalize(std::vector<float>& passageVector) const;  // makes each encoder's part unit length

private:
    std::vector<std::unique_ptr<const Encoder>> parts_;
    size_t dim_ = 0;
    double offset_ = 0;
    std::optional<Glossary> glossary_;
    std::unique_ptr<const PairModel> secondLook_;
    std::filesystem::path answerFile_;
    mutable std::once_flag answersLoaded_;
    mutable std::unique_ptr<const AnswerModel> answers_;
    Digest digest_{};
};

}  // namespace vs
