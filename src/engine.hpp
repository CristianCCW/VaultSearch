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
    bool exhaustive = false;  // computes every similarity exactly; same results, slower (for tests)
    bool secondLook = true;   // lets a model that reads question and text together reorder close results
    bool read = false;        // looks for the answer in the best passages; those that hold one move up
    Mode mode = Mode::Hybrid;
    size_t limit = 10;
    Fusion fusion = Fusion::Weighted;
    double semanticWeight = 0.9;  // chosen on the development half of data/eval, see README
    static constexpr size_t kMaxLimit = 100;
    static constexpr size_t kMaxQueryBytes = 2000;
};

struct Highlight {
    uint32_t begin, end;  // byte range in Hit::snippet
    bool answer = false;  // these words answer the question, rather than repeat it
};

struct Hit {
    std::string id, title, source, summary;
    Level level = Level::Public;
    double score = 0;     // what results are ordered by
    double keyword = 0;   // BM25
    double coverage = 0;  // BM25 as a share of what a perfect keyword match would score, 0..1
    double semantic = 0;  // similarity of the best passage, 0 (unrelated) to 1
    uint32_t begin = 0, end = 0;  // the matching passage, as a byte range of the document's text
    Pages pages = {};             // of the marked words, in a PDF, slides or a workbook
    std::string place = {};       // the same in words, see placeName
    std::string snippet;
    double words = 0;             // share of the question's words in the title and this passage, by how rare they are
    std::vector<Highlight> highlights;
    bool read = false;                          // whether an answer was looked for
    uint32_t answerBegin = 0, answerEnd = 0;    // the words that fit the question best, in the document's text
    double margin = 0;                          // how much better they fit than "no answer here"
    bool answered() const { return read && margin > 4; }  // chosen on separate questions, see docs/answers.md
    bool fromRow = false;                       // the answer is in the row of a table that the question names
};

// True when even the best result is probably not an answer. A question that no document fits in its
// own words counts as such too: the glossary always finds some entry. Depends only on visible results.
bool isWeakMatch(const std::vector<Hit>& hits, const Glossary::Match& match = {});

class SearchEngine {
public:
    SearchEngine(std::shared_ptr<const Embedder> model, std::shared_ptr<const Index> index, ThreadPool& pool);

    // `match` receives the glossary entry the question was linked to, if any.
    std::vector<Hit> search(const AccessContext& who, std::string_view query, const SearchOptions& opt = {},
                            Glossary::Match* match = nullptr) const;
    // The vector to search with: the question, moved towards a glossary entry if one fits better
    // than the documents in the view. Like everything else, it depends on no other document.
    std::vector<float> questionVector(const AuthorizedView& view, std::string_view query,
                                      Glossary::Match* match = nullptr) const;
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
