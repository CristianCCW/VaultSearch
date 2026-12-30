// The searchable corpus, split into one shard per distinct access rule.
//
// Each shard has its own inverted index and vector matrix. A search receives an
// AuthorizedView, which holds only the shards its user may read, so data the user may not
// read is never touched: not scored, not counted in term statistics, not timed.
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "embedder.hpp"
#include "policy.hpp"
#include "threadpool.hpp"

namespace vs {

inline constexpr size_t kMaxIdBytes = 1024;  // of a document

struct Document {
    std::string id, title, source, text;
    Acl acl;
    std::string summary = {};  // optional: what it is about in everyday words, searched by meaning as well
};

struct Passage {
    uint32_t begin = 0, end = 0;  // byte range in Document::text; empty for the summary
};

struct EmbeddedDocument {
    Document doc;
    std::vector<Passage> passages;
    std::vector<float> vectors;  // passages.size() * dim, unit length
};

// The pages a passage is on, counted from 1. Both are 0 if the text does not say where its pages end.
struct Pages {
    uint32_t first = 0, last = 0;
};
Pages pagesOf(std::string_view text, const Passage& passage);
// "Page 3", "Slides 2 to 3" or "Sheet Prices", after the kind of file in the id. Empty without pages.
std::string placeName(std::string_view id, std::string_view text, const Pages& pages);

std::vector<Passage> splitPassages(const std::string& text, const WordPiece& tok, size_t maxTokens);

// Precomputed passage vectors, looked up by a digest of the exact model input. Ships with the
// demo corpus so that the first start does not have to run the model on 1,285 documents.
class VectorCache {
public:
    static VectorCache load(const std::filesystem::path& file, const Embedder& model);  // throws if made by another model
    void save(const std::filesystem::path& file, const Embedder& model) const;
    void add(std::string_view input, std::vector<float> vector);
    void add(const EmbeddedDocument& doc, const Embedder& model);  // all its passages
    const std::vector<float>* find(std::string_view input) const;

private:
    std::map<Digest, std::vector<float>> vectors_;
};

EmbeddedDocument embedDocument(Document doc, const Embedder& model, const VectorCache* cache = nullptr, ThreadPool* pool = nullptr);

struct Posting {
    uint32_t doc;
    uint32_t weight;  // body count + kTitleWeight * title count
};

// An 8-bit copy of a vector: vector = scale * codes + rest, where the rest has length `error`.
struct Coarse {
    float scale = 0, error = 0;
};

class Shard {
public:
    static constexpr uint32_t kTitleWeight = 2;

    Shard(Acl acl, std::vector<EmbeddedDocument> docs, size_t dim, ThreadPool& pool);

    const Acl& acl() const { return acl_; }
    size_t docCount() const { return docs_.size(); }
    size_t passageCount() const { return passageDoc_.size(); }
    uint64_t totalLength() const { return totalLength_; }
    uint32_t length(uint32_t doc) const { return length_[doc]; }
    const Document& doc(uint32_t i) const { return docs_[i]; }
    const float* vector(size_t passage) const { return &vectors_[passage * dim_]; }
    const int8_t* codes(size_t passage) const { return &codes_[passage * dim_]; }
    const Coarse& coarse(size_t passage) const { return coarse_[passage]; }
    uint32_t passageDoc(size_t p) const { return passageDoc_[p]; }
    const Passage& passage(size_t p) const { return passages_[p]; }
    size_t firstPassage(uint32_t doc) const { return firstPassage_[doc]; }  // valid for doc == docCount()
    static uint64_t hash(std::string_view term) { return std::hash<std::string_view>{}(term); }
    std::span<const Posting> postings(std::string_view term) const { return postings(term, hash(term)); }
    std::span<const Posting> postings(std::string_view term, uint64_t hash) const;  // to ask many shards for one term
    size_t keywordBytes() const;  // memory of the inverted index, about
    const Document* find(std::string_view id) const;
    EmbeddedDocument extract(uint32_t doc) const;

private:
    Acl acl_;
    size_t dim_;
    std::vector<Document> docs_;  // sorted by id
    std::vector<Passage> passages_;
    std::vector<uint32_t> passageDoc_;
    std::vector<size_t> firstPassage_;
    std::vector<float> vectors_;
    std::vector<int8_t> codes_;
    std::vector<Coarse> coarse_;
    std::vector<std::string> terms_;  // sorted
    std::vector<uint32_t> slots_;     // a hash table: number of the term + 1, or 0; its size is a power of two
    std::vector<size_t> termStart_;
    std::vector<Posting> postings_;
    std::vector<uint32_t> length_;
    uint64_t totalLength_ = 0;
};

class AuthorizedView;

class Index {
public:
    Index(size_t dim, Digest model) : dim_(dim), model_(model) {}
    // Throws if two documents share an id.
    static std::shared_ptr<const Index> build(std::vector<EmbeddedDocument> docs, size_t dim, const Digest& model,
                                              ThreadPool& pool);

    // The index after adding or replacing `put` and removing `gone`. Shards that neither touches
    // are shared with this one, not built again.
    std::shared_ptr<const Index> with(std::vector<EmbeddedDocument> put, const std::set<std::string>& gone,
                                      ThreadPool& pool) const;

    size_t dim() const { return dim_; }
    const Digest& modelDigest() const { return model_; }
    size_t docCount() const;
    size_t passageCount() const;
    size_t shardCount() const { return shards_.size(); }
    size_t keywordBytes() const;

    // Administrative access to everything; used for ingest and storage, never for search.
    std::vector<EmbeddedDocument> exportAll() const;
    bool containsId(std::string_view id) const;
    std::optional<EmbeddedDocument> extract(std::string_view id) const;

    Bytes serialize() const;
    static std::shared_ptr<const Index> deserialize(std::span<const uint8_t> data, ThreadPool& pool);

private:
    friend class AuthorizedView;
    void addShards(std::vector<EmbeddedDocument> docs, ThreadPool& pool);
    void listRoles();
    size_t dim_;
    Digest model_;
    std::vector<std::shared_ptr<const Shard>> shards_;
    std::vector<std::pair<std::string, std::vector<uint32_t>>> byRole_;  // sorted; the shards whose rule allows the role
};

class AuthorizedView {
public:
    // Looks only at rules that allow one of the person's roles, so the time says nothing about the others.
    AuthorizedView(const Index& index, const AccessContext& who);

    const std::vector<std::shared_ptr<const Shard>>& shards() const { return shards_; }
    size_t docCount() const { return docCount_; }
    double averageLength() const;
    const Document* find(std::string_view id) const;  // null for "absent" and "not allowed" alike

private:
    std::vector<std::shared_ptr<const Shard>> shards_;
    size_t docCount_ = 0;
    uint64_t totalLength_ = 0;
};

}  // namespace vs
