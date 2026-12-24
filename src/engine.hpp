// Query execution: BM25, exact vector search and their combination.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "index.hpp"

namespace vs {

enum class Mode { Keyword, Semantic, Hybrid };
enum class Fusion { Weighted, ReciprocalRank };
Mode parseMode(std::string_view s);
const char* modeName(Mode m);

struct SearchOptions {
    Mode mode = Mode::Hybrid;
    size_t limit = 10;
    Fusion fusion = Fusion::Weighted;
    double semanticWeight = 0.8;  // chosen on the development half of data/eval, see README
    static constexpr size_t kMaxLimit = 100;
    static constexpr size_t kMaxQueryBytes = 2000;
};

struct Highlight {
    uint32_t begin, end;  // byte range in Hit::snippet
};

struct Hit {
    std::string id, title, source;
    Level level = Level::Public;
    double score = 0;     // what results are ordered by
    double keyword = 0;   // BM25
    double semantic = 0;  // cosine similarity of the best passage
    std::string snippet;
    std::vector<Highlight> highlights;
};

class SearchEngine {
public:
    SearchEngine(std::shared_ptr<const Embedder> model, std::shared_ptr<const Index> index, ThreadPool& pool);

    std::vector<Hit> search(const AccessContext& who, std::string_view query, const SearchOptions& opt = {}) const;
    // Same, with a precomputed query vector (benchmarks). Empty vector = keyword only.
    std::vector<Hit> search(const AuthorizedView& view, std::string_view query, const std::vector<float>& queryVector,
                            const SearchOptions& opt) const;

    const Index& index() const { return *index_; }

private:
    std::shared_ptr<const Embedder> model_;
    std::shared_ptr<const Index> index_;
    ThreadPool& pool_;
};

}  // namespace vs
