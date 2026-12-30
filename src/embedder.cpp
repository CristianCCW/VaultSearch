#include "embedder.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include "crypto.hpp"
#include "serialize.hpp"
#include "text.hpp"

namespace vs {
namespace {

constexpr const char* kSecondLookFile = "second-look.pair";
constexpr const char* kAnswerFile = "answer.span";

std::vector<float> readFloats(ByteReader& r, size_t n) {
    std::vector<float> v(n);
    std::memcpy(v.data(), r.need(n * sizeof(float)), n * sizeof(float));
    if (!std::all_of(v.begin(), v.end(), [](float f) { return std::isfinite(f); }))
        throw Error("model file contains a non-finite weight");
    return v;
}

// Large models are stored in several files (x.vsm, x.vsm.2, ...), because code hosts limit file sizes.
Bytes readParts(const std::filesystem::path& file) {
    Bytes all = readFile(file);
    for (int part = 2;; ++part) {
        std::filesystem::path next = file;
        next += "." + std::to_string(part);
        if (!std::filesystem::exists(next)) return all;
        const Bytes more = readFile(next);
        all.insert(all.end(), more.begin(), more.end());
    }
}

// Unpacking a new release over an old one leaves the old models behind. They are not used.
bool fromEarlierVersion(const std::filesystem::path& file) {
    char magic[8] = {};
    std::ifstream(file, std::ios::binary).read(magic, sizeof magic);
    return std::memcmp(magic, "VSMODEL", 7) == 0 && magic[7] < '4';
}

template <class F>
void forEach(ThreadPool* pool, size_t n, const F& fn) {
    if (pool) return pool->parallelFor(n, fn);
    for (size_t i = 0; i < n; ++i) fn(i);
}

}  // namespace

void WordPiece::setVocab(std::vector<std::string> words) {
    words_ = std::move(words);
    ids_.reserve(words_.size() * 2);
    for (size_t i = 0; i < words_.size(); ++i) ids_.emplace(words_[i], static_cast<int32_t>(i));
    cls_ = find("[CLS]");
    sep_ = find("[SEP]");
    unk_ = find("[UNK]");
    if (cls_ < 0 || sep_ < 0 || unk_ < 0) throw Error("model vocabulary lacks special tokens");
}

int32_t WordPiece::find(std::string_view s) const {
    auto it = ids_.find(s);
    return it == ids_.end() ? -1 : it->second;
}

void WordPiece::addWord(const std::string& w, std::vector<int32_t>& out) const {
    size_t chars = static_cast<size_t>(std::count_if(w.begin(), w.end(), [](char c) { return (c & 0xC0) != 0x80; }));
    if (chars > 100) return out.push_back(unk_);
    size_t mark = out.size(), start = 0;
    std::string piece;
    while (start < w.size()) {
        size_t end = w.size();
        int32_t id = -1;
        for (; end > start; --end) {
            if (end < w.size() && (w[end] & 0xC0) == 0x80) continue;  // not a character boundary
            piece.assign(start ? "##" : "");
            piece.append(w, start, end - start);
            if ((id = find(piece)) >= 0) break;
        }
        if (id < 0) {
            out.resize(mark);
            return out.push_back(unk_);
        }
        out.push_back(id);
        start = end;
    }
}

std::vector<int32_t> WordPiece::tokenize(std::string_view text, std::vector<Place>* places) const {
    std::vector<int32_t> out;
    std::string word;
    std::u32string folded;
    size_t begin = 0, end = 0;  // of the word, in the text
    auto flush = [&] {
        if (!word.empty()) addWord(word, out);
        word.clear();
        if (places) places->resize(out.size(), {static_cast<uint32_t>(begin), static_cast<uint32_t>(end)});
    };
    for (size_t i = 0; i < text.size();) {
        const size_t at = i;
        char32_t c = uni::next(text, i);
        if (c == 0 || c == 0xFFFD || uni::isControl(c)) continue;
        if (uni::isSpace(c)) {
            flush();
            continue;
        }
        bool alone = uni::isCjk(c);
        if (alone) flush();
        folded.clear();
        uni::fold(c, folded);
        for (char32_t f : folded) {
            if (uni::isPunct(f)) flush();
            if (word.empty()) begin = at;
            uni::append(word, f);
            end = i;
            if (uni::isPunct(f)) flush();
        }
        if (alone) flush();
    }
    flush();
    return out;
}

template <class Rest>
void Bert::load(ByteReader& r, size_t types, const Rest& rest) {
    vocab_ = r.get<uint32_t>();
    hidden_ = r.get<uint32_t>();
    const size_t nLayers = r.get<uint32_t>();
    heads_ = r.get<uint32_t>();
    ffn_ = r.get<uint32_t>();
    maxPos_ = r.get<uint32_t>();
    maxSeq_ = r.get<uint32_t>();
    if (!vocab_ || vocab_ > 1000000 || !hidden_ || hidden_ > 4096 || !heads_ || hidden_ % heads_ || nLayers > 64 ||
        !ffn_ || ffn_ > 65536 || maxPos_ > 65536 || maxSeq_ < 8 || maxSeq_ > maxPos_)
        throw Error("unsupported model configuration");
    rest();
    std::vector<std::string> words;
    words.reserve(vocab_);
    for (size_t i = 0; i < vocab_; ++i) {
        size_t n = r.get<uint16_t>();
        const uint8_t* p = r.need(n);
        words.emplace_back(p, p + n);
    }
    tok_.setVocab(std::move(words));

    auto table = [&](Table& t, size_t rows) {
        t.scale = readFloats(r, rows);
        const uint8_t* p = r.need(rows * hidden_);
        t.codes.assign(p, p + rows * hidden_);
    };
    table(wordEmb_, vocab_);
    table(posEmb_, maxPos_);
    typeEmb_ = readFloats(r, types * hidden_);
    auto norm = [&](Norm& n) {
        n.scale = readFloats(r, hidden_);
        n.shift = readFloats(r, hidden_);
    };
    auto dense = [&](Dense& d, size_t in, size_t outDim) {
        const auto scales = readFloats(r, outDim);
        d.w.pack(reinterpret_cast<const int8_t*>(r.need(in * outDim)), scales.data(), in, outDim);
        d.b = readFloats(r, outDim);
    };
    norm(embNorm_);
    layers_.resize(nLayers);
    for (Layer& l : layers_) {
        for (Dense* d : {&l.q, &l.k, &l.v, &l.attnOut}) dense(*d, hidden_, hidden_);
        norm(l.attnNorm);
        dense(l.up, hidden_, ffn_);
        dense(l.down, ffn_, hidden_);
        norm(l.outNorm);
    }
}

void Bert::Table::addRow(size_t row, std::vector<float>::iterator out, size_t n) const {
    const int8_t* c = &codes[row * n];
    for (size_t i = 0; i < n; ++i) out[static_cast<ptrdiff_t>(i)] += scale[row] * static_cast<float>(c[i]);
}

void Bert::apply(const Dense& d, const simd::QuantizedRows& x, float* out) const {
    simd::matmulColumns(x, d.w, d.b.data(), out, d.w.n, 0, d.w.n);
}

void Bert::normalize(const Norm& n, float* x, size_t rows) const {
    for (size_t t = 0; t < rows; ++t) simd::layerNorm(x + t * hidden_, n.scale.data(), n.shift.data(), hidden_);
}

namespace {

// Working memory of one step, kept by each thread. In a process that holds a large vault, asking
// the system for it anew every time took as long as the work itself.
struct Scratch {
    simd::QuantizedRows in;
    simd::PackedMatrix keys, values;
    std::vector<float> turned, att, y, up;
};
Scratch& scratch() {
    thread_local Scratch s;
    return s;
}

}  // namespace

// Only attention mixes tokens, and only those of one text. Everything else works on the rows of
// all texts together, in blocks that are small enough for the cache and spread evenly over threads.
std::vector<float> Bert::run(const std::vector<Input>& texts, bool firstOnly, ThreadPool* pool) const {
    constexpr size_t kRows = 24;
    const size_t H = hidden_, dh = H / heads_;
    std::vector<size_t> start{0};  // the first row of each text
    for (const Input& in : texts) start.push_back(start.back() + in.ids.size());
    size_t rows = start.back();
    if (rows < 2 * kRows) pool = nullptr;  // waking other threads would take longer than the work
    const auto forRows = [&](const auto& fn) {
        forEach(pool, (rows + kRows - 1) / kRows, [&](size_t i) { fn(i * kRows, std::min(kRows, rows - i * kRows)); });
    };

    std::vector<float> x(rows * H), q(rows * H), k(rows * H), v(rows * H), ctx(rows * H);
    for (size_t i = 0; i < texts.size(); ++i)
        for (size_t t = 0; t < texts[i].ids.size(); ++t) {
            const auto row = x.begin() + static_cast<ptrdiff_t>((start[i] + t) * H);
            std::copy_n(typeEmb_.begin() + static_cast<ptrdiff_t>(t < texts[i].second ? 0 : H), H, row);
            wordEmb_.addRow(static_cast<size_t>(texts[i].ids[t]), row, H);
            posEmb_.addRow(t, row, H);
        }
    normalize(embNorm_, x.data(), rows);

    const float scale = 1.0f / std::sqrt(static_cast<float>(dh));
    for (const Layer& l : layers_) {
        forRows([&](size_t r, size_t n) {
            simd::QuantizedRows& in = scratch().in;
            in.assign(&x[r * H], n, H);
            apply(l.q, in, &q[r * H]);
            apply(l.k, in, &k[r * H]);
            apply(l.v, in, &v[r * H]);
        });
        // Nothing reads the other rows after the last layer, so only the first of each text is finished.
        const bool shorten = firstOnly && &l == &layers_.back();
        forEach(pool, texts.size() * heads_, [&](size_t i) {
            const size_t text = i / heads_, h = i % heads_, T = texts[text].ids.size(), at = start[text] * H + h * dh;
            const size_t wanted = shorten ? 1 : T;
            auto& [in, pk, pv, kt, att, y, up] = scratch();
            kt.resize(T * dh);
            att.resize(wanted * T);
            for (size_t t = 0; t < T; ++t)
                for (size_t j = 0; j < dh; ++j) kt[j * T + t] = scale * k[at + t * H + j];
            pk.pack(kt.data(), dh, T, T);
            simd::matmul(&q[at], H, wanted, pk, att.data(), T);
            for (size_t t = 0; t < wanted; ++t) simd::softmax(&att[t * T], T);
            pv.pack(&v[at], T, dh, H);
            simd::matmul(att.data(), T, wanted, pv, &ctx[at], H);
        });
        if (shorten) {
            rows = texts.size();
            for (size_t i = 0; i < rows; ++i) {
                std::copy_n(&x[start[i] * H], H, &x[i * H]);
                std::copy_n(&ctx[start[i] * H], H, &ctx[i * H]);
            }
            x.resize(rows * H);
        }
        forRows([&](size_t r, size_t n) {
            auto& [in, pk, pv, kt, att, y, up] = scratch();
            y.resize(n * H);
            up.resize(n * ffn_);
            float* const to = &x[r * H];
            in.assign(&ctx[r * H], n, H);
            apply(l.attnOut, in, y.data());
            simd::addInPlace(to, y.data(), n * H);
            normalize(l.attnNorm, to, n);
            in.assign(to, n, H);
            apply(l.up, in, up.data());
            simd::gelu(up.data(), n * ffn_);
            in.assign(up.data(), n, ffn_);
            apply(l.down, in, y.data());
            simd::addInPlace(to, y.data(), n * H);
            normalize(l.outNorm, to, n);
        });
    }
    return x;
}

Encoder::Encoder(const std::filesystem::path& file) {
    const Bytes raw = readParts(file);
    digest_ = blake2b(raw);
    ByteReader r(raw);
    if (std::memcmp(r.need(8), "VSMODEL4", 8) != 0) throw Error("not a VaultSearch model file: " + file.string());
    load(r, 1, [&] {
        out_ = r.get<uint32_t>();
        cosineFloor_ = r.get<float>();
        queryPrefix_ = r.str();
        if (!out_ || out_ > 4096 || !(cosineFloor_ >= 0 && cosineFloor_ < 1)) throw Error("unsupported model configuration");
    });
    projection_.pack(readFloats(r, hidden_ * out_).data(), hidden_, out_, out_);
    projectionShift_ = readFloats(r, out_);
    if (r.remaining()) throw Error("model file has trailing data");
}

std::vector<float> Encoder::embedQuery(std::string_view question, ThreadPool* pool) const {
    return embed(queryPrefix_ + std::string(question), pool);
}

std::vector<float> Encoder::embed(std::string_view text, ThreadPool* pool) const {
    std::vector<int32_t> ids = tok_.tokenize(text);
    if (ids.size() > maxSeq_ - 2) ids.resize(maxSeq_ - 2);
    ids.insert(ids.begin(), tok_.cls());
    ids.push_back(tok_.sep());

    const size_t T = ids.size(), H = hidden_;
    const std::vector<float> x = run({{std::move(ids), T}}, false, pool);
    std::vector<float> mean(H), out(out_);
    for (size_t t = 0; t < T; ++t) simd::addInPlace(mean.data(), &x[t * H], H);
    for (float& f : mean) f /= static_cast<float>(T);
    simd::matmul(mean.data(), H, 1, projection_, out.data(), out_);
    simd::addInPlace(out.data(), projectionShift_.data(), out_);
    float len = std::sqrt(simd::dot(out.data(), out.data(), out.size()));
    if (!(len > 0)) throw Error("embedding failed");
    for (float& f : out) f /= len;
    return out;
}

PairModel::PairModel(const std::filesystem::path& file) {
    const Bytes raw = readParts(file);
    ByteReader r(raw);
    if (std::memcmp(r.need(8), "VSPAIR01", 8) != 0) throw Error("not a VaultSearch pair model: " + file.string());
    load(r, 2, [] {});
    pooler_.pack(readFloats(r, hidden_ * hidden_).data(), hidden_, hidden_, hidden_);
    poolerShift_ = readFloats(r, hidden_);
    head_ = readFloats(r, hidden_);
    headShift_ = readFloats(r, 1)[0];
    if (r.remaining()) throw Error("model file has trailing data");
}

std::vector<double> PairModel::answers(std::string_view question, const std::vector<std::string>& texts, ThreadPool* pool) const {
    std::vector<int32_t> start = tok_.tokenize(question);
    start.resize(std::min(start.size(), maxSeq_ / 2));
    start.insert(start.begin(), tok_.cls());
    start.push_back(tok_.sep());
    std::vector<Input> pairs;
    for (const std::string& text : texts) {
        std::vector<int32_t> ids = start, more = tok_.tokenize(text);
        more.resize(std::min(more.size(), maxSeq_ - 1 - start.size()));
        ids.insert(ids.end(), more.begin(), more.end());
        ids.push_back(tok_.sep());
        pairs.push_back({std::move(ids), start.size()});
    }

    const std::vector<float> x = run(pairs, true, pool);
    std::vector<double> out;
    std::vector<float> pooled(hidden_);
    for (size_t p = 0; p < pairs.size(); ++p) {
        simd::matmul(&x[p * hidden_], hidden_, 1, pooler_, pooled.data(), hidden_);
        double sum = headShift_;
        for (size_t i = 0; i < hidden_; ++i) sum += std::tanh(pooled[i] + poolerShift_[i]) * head_[i];
        out.push_back(1 / (1 + std::exp(-sum)));
    }
    return out;
}

AnswerModel::AnswerModel(const std::filesystem::path& file) {
    const Bytes raw = readParts(file);
    ByteReader r(raw);
    if (std::memcmp(r.need(8), "VSSPAN01", 8) != 0) throw Error("not a VaultSearch answer model: " + file.string());
    load(r, 2, [] {});
    startHead_ = readFloats(r, hidden_);
    startShift_ = readFloats(r, 1)[0];
    endHead_ = readFloats(r, hidden_);
    endShift_ = readFloats(r, 1)[0];
    if (r.remaining()) throw Error("model file has trailing data");
}

std::vector<AnswerModel::Answer> AnswerModel::find(std::string_view question, const std::vector<std::string>& texts,
                                                   const std::vector<size_t>& skip, ThreadPool* pool) const {
    constexpr size_t kQuestion = 64, kLongest = 30;  // tokens, as in the model's training
    std::vector<int32_t> start = tok_.tokenize(question);
    start.resize(std::min(start.size(), kQuestion));
    start.insert(start.begin(), tok_.cls());
    start.push_back(tok_.sep());
    std::vector<Input> pairs;
    std::vector<std::vector<WordPiece::Place>> places(texts.size());
    for (size_t p = 0; p < texts.size(); ++p) {
        std::vector<int32_t> ids = start, more = tok_.tokenize(texts[p], &places[p]);
        more.resize(std::min(more.size(), maxSeq_ - 1 - start.size()));
        places[p].resize(more.size());
        ids.insert(ids.end(), more.begin(), more.end());
        ids.push_back(tok_.sep());
        pairs.push_back({std::move(ids), start.size()});
    }

    const std::vector<float> x = run(pairs, false, pool);
    std::vector<Answer> out;
    size_t row = 0;
    for (size_t p = 0; p < pairs.size(); ++p) {
        const size_t n = pairs[p].ids.size(), first = start.size();
        std::vector<float> from(n), to(n);
        for (size_t t = 0; t < n; ++t) {
            from[t] = simd::dot(&x[(row + t) * hidden_], startHead_.data(), hidden_) + startShift_;
            to[t] = simd::dot(&x[(row + t) * hidden_], endHead_.data(), hidden_) + endShift_;
        }
        row += n;
        Answer best;
        float top = -INFINITY;
        for (size_t i = 0; i < places[p].size(); ++i) {
            if (places[p][i].begin < skip[p]) continue;
            for (size_t j = i; j < places[p].size() && j < i + kLongest; ++j) {
                const float score = from[first + i] + to[first + j];
                if (score <= top) continue;
                top = score;
                best = {places[p][i].begin, places[p][j].end, 0};
            }
        }
        best.margin = static_cast<double>(top) - from[0] - to[0];
        out.push_back(best);
    }
    return out;
}

Embedder::Embedder(const std::filesystem::path& source) {
    std::vector<std::filesystem::path> files;
    if (std::filesystem::is_directory(source)) {
        for (auto& e : std::filesystem::directory_iterator(source))
            if (e.path().extension() == ".vsm" && !fromEarlierVersion(e.path())) files.push_back(e.path());
        std::sort(files.begin(), files.end());
        if (files.empty()) throw Error("no current .vsm model files in " + source.string());
    } else {
        files.push_back(source);
    }
    Bytes digests;
    const auto n = static_cast<double>(files.size());
    for (auto& f : files) {
        parts_.push_back(std::make_unique<const Encoder>(f));
        const Encoder& e = *parts_.back();
        dim_ += e.dim();
        offset_ += e.cosineFloor() / (1 - e.cosineFloor()) / n;
        digests.insert(digests.end(), e.digest().begin(), e.digest().end());
    }
    digest_ = blake2b(digests);
    // The digest leaves the glossary out: it affects questions only, so stored vectors stay valid.
    // So does the second look, for the same reason.
    if (std::filesystem::exists(source / kSecondLookFile)) secondLook_ = std::make_unique<const PairModel>(source / kSecondLookFile);
    if (std::filesystem::exists(source / kAnswerFile)) answerFile_ = source / kAnswerFile;
    if (std::filesystem::exists(source / kGlossaryFile)) glossary_.emplace(source / kGlossaryFile, *this);
}

const AnswerModel* Embedder::answers() const {
    std::call_once(answersLoaded_, [&] {
        if (!answerFile_.empty()) answers_ = std::make_unique<const AnswerModel>(answerFile_);
    });
    return answers_.get();
}

std::vector<float> Embedder::embed(std::string_view text) const {
    std::vector<float> out;
    out.reserve(dim_);
    for (auto& e : parts_) {
        auto v = e->embed(text);
        out.insert(out.end(), v.begin(), v.end());
    }
    return out;
}

std::vector<float> Embedder::embedQuestion(std::string_view question, ThreadPool* pool) const {
    std::vector<std::vector<float>> vecs(parts_.size());
    forEach(pool, parts_.size(), [&](size_t i) { vecs[i] = parts_[i]->embedQuery(question, pool); });
    std::vector<float> out;
    out.reserve(dim_);
    for (auto& v : vecs) out.insert(out.end(), v.begin(), v.end());
    return out;
}

void Embedder::weigh(std::vector<float>& question) const {
    size_t at = 0;
    for (auto& e : parts_) {
        const auto w = static_cast<float>(1 / (1 - e->cosineFloor()) / static_cast<double>(parts_.size()));
        for (size_t i = 0; i < e->dim(); ++i) question[at++] *= w;
    }
}

std::vector<float> Embedder::embedQuery(std::string_view question, ThreadPool* pool) const {
    std::vector<float> v = embedQuestion(question, pool);
    weigh(v);
    return v;
}

void Embedder::normalize(std::vector<float>& v) const {
    size_t at = 0;
    for (auto& e : parts_) {
        float len = std::sqrt(simd::dot(&v[at], &v[at], e->dim()));
        if (!(len > 0)) throw Error("damaged vector");
        for (size_t i = 0; i < e->dim(); ++i) v[at + i] /= len;
        at += e->dim();
    }
}

}  // namespace vs
