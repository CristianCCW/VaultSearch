#include "engine.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include "text.hpp"

namespace vs {
namespace {

constexpr double kK1 = 1.2, kB = 0.75;
constexpr double kRrfK = 60;
constexpr double kMinSemantic = 0.05;  // weaker semantic matches are noise
constexpr size_t kBlock = 2048;      // vectors per parallel work item

struct Scored {
    uint32_t shard, doc;
    double keyword = 0, semantic = 0, score = 0;
    size_t passage = 0;
};

struct QueryTerm {
    std::string text;
    double count = 0, idf = 0;
    bool identifier = false;
};

// Every statistic comes from the view, i.e. only from documents this user may read. With
// corpus-wide statistics, score changes would reveal words that occur in hidden documents.
struct PreparedQuery {
    std::vector<QueryTerm> terms;  // those that occur in the view
    double ceiling = 0;            // BM25 limit for a document that contains every query term
};

PreparedQuery prepareTerms(const AuthorizedView& view, std::string_view query) {
    std::map<std::string, QueryTerm> unique;
    for (Term& t : analyze(query)) {
        QueryTerm& q = unique[t.text];
        q.count += 1;
        q.identifier |= t.identifier;
        q.text = std::move(t.text);
    }
    PreparedQuery out;
    const auto n = static_cast<double>(view.docCount());
    for (auto& [text, q] : unique) {
        size_t df = 0;
        for (auto& s : view.shards()) df += s->postings(text).size();
        auto d = static_cast<double>(df);
        q.idf = std::log(1 + (n - d + 0.5) / (d + 0.5));
        out.ceiling += q.count * q.idf * (kK1 + 1);
        if (df > 0) out.terms.push_back(std::move(q));
    }
    return out;
}

std::vector<double> keywordScores(const Shard& s, const std::vector<QueryTerm>& terms, double avgLen) {
    std::vector<double> score(s.docCount(), 0.0);
    for (auto& t : terms)
        for (const Posting& p : s.postings(t.text)) {
            double tf = p.weight;
            double norm = kK1 * (1 - kB + kB * s.length(p.doc) / avgLen);
            score[p.doc] += t.count * t.idf * tf * (kK1 + 1) / (tf + norm);
        }
    return score;
}

struct Best {
    float cosine = -2;
    size_t passage = 0;
};

// Parallel exact scan: best passage per document, for every shard.
std::vector<std::vector<Best>> semanticScores(const AuthorizedView& view, const std::vector<float>& q, ThreadPool& pool) {
    struct Block {
        size_t shard, begin, end;
    };
    std::vector<Block> blocks;
    std::vector<std::vector<Best>> best;
    for (size_t s = 0; s < view.shards().size(); ++s) {
        const Shard& sh = *view.shards()[s];
        best.emplace_back(sh.docCount());
        // Cut only between documents, so no two threads write the same entry.
        for (uint32_t d = 0; d < sh.docCount();) {
            size_t b = sh.firstPassage(d);
            uint32_t e = d;
            while (e < sh.docCount() && sh.firstPassage(e) - b < kBlock) ++e;
            blocks.push_back({s, b, sh.firstPassage(e)});
            d = e;
        }
    }
    pool.parallelFor(blocks.size(), [&](size_t i) {
        const Block& k = blocks[i];
        const Shard& sh = *view.shards()[k.shard];
        for (size_t p = k.begin; p < k.end; ++p) {
            float c = simd::dot(q.data(), sh.vector(p), q.size());
            Best& b = best[k.shard][sh.passageDoc(p)];
            if (c > b.cosine) b = {c, p};
        }
    });
    return best;
}

// Someone who types "AC-2" wants the document called AC-2, not one that merely cites it.
void markNamed(const Shard& s, const std::vector<QueryTerm>& terms, std::vector<double>& bonus) {
    for (auto& t : terms) {
        if (!t.identifier) continue;
        for (const Posting& p : s.postings(t.text))
            for (const Term& w : analyze(s.doc(p.doc).title))
                if (w.identifier && w.text == t.text) bonus[p.doc] = 1;
    }
}

double share(double keyword, double ceiling) { return ceiling > 0 ? keyword / ceiling : 0; }

double weightedScore(const Scored& d, double keywordCeiling, const SearchOptions& opt) {
    if (opt.mode == Mode::Keyword) return d.keyword;
    if (opt.mode == Mode::Semantic) return d.semantic;
    // Both parts are on an absolute 0..1 scale. Dividing by the best result instead would
    // turn one shared common word into a "perfect" keyword match.
    return opt.semanticWeight * d.semantic + (1 - opt.semanticWeight) * share(d.keyword, keywordCeiling);
}

using Order = std::function<bool(const Scored&, const Scored&)>;

void addReciprocalRanks(std::vector<Scored>& docs, double Scored::*field, double floor, const Order& byId) {
    std::sort(docs.begin(), docs.end(), [&](const Scored& a, const Scored& b) {
        return a.*field != b.*field ? a.*field > b.*field : byId(a, b);
    });
    for (size_t r = 0; r < docs.size() && docs[r].*field > floor; ++r)
        docs[r].score += 1 / (kRrfK + static_cast<double>(r) + 1);
}

// Picks the stretch of the passage covering the most distinct query terms.
void makeSnippet(const Document& d, const Passage& p, const std::set<std::string>& terms, Hit& hit) {
    constexpr size_t kLength = 280;
    std::string_view text = std::string_view(d.text).substr(p.begin, p.end - p.begin);
    std::vector<Term> found;
    for (Term& t : analyze(text))
        if (terms.contains(t.text)) found.push_back(std::move(t));

    size_t begin = 0, bestScore = 0;
    for (size_t i = 0; i < found.size(); ++i) {
        std::set<std::string_view> distinct;
        size_t n = 0;
        for (size_t j = i; j < found.size() && found[j].end <= found[i].begin + kLength - 40; ++j, ++n)
            distinct.insert(found[j].text);
        size_t score = distinct.size() * 1000 + n;
        if (score > bestScore) {
            bestScore = score;
            begin = found[i].begin;
        }
    }
    begin = begin > 40 ? begin - 40 : 0;
    if (text.size() <= kLength) begin = 0;
    else begin = std::min(begin, text.size() - kLength);
    if (begin > 0) {
        size_t sp = text.find_first_of(" \n", begin);
        if (sp != std::string_view::npos && sp < begin + 40) begin = sp + 1;
        while (begin < text.size() && (text[begin] & 0xC0) == 0x80) ++begin;
    }
    size_t end = std::min(text.size(), begin + kLength);
    if (end < text.size()) {
        size_t sp = text.find_last_of(" \n", end);
        if (sp != std::string_view::npos && sp > begin + kLength / 2) end = sp;
        while (end > begin && (text[end] & 0xC0) == 0x80) --end;
    }
    const std::string lead = begin > 0 ? "… " : "";
    hit.snippet = lead + std::string(text.substr(begin, end - begin)) + (end < text.size() ? " …" : "");
    std::replace(hit.snippet.begin(), hit.snippet.end(), '\n', ' ');
    for (auto& t : found) {
        if (t.begin < begin || t.end > end) continue;
        auto b = static_cast<uint32_t>(t.begin - begin + lead.size()), e = static_cast<uint32_t>(t.end - begin + lead.size());
        if (!hit.highlights.empty() && b < hit.highlights.back().end)
            hit.highlights.back().end = std::max(hit.highlights.back().end, e);
        else
            hit.highlights.push_back({b, e});
    }
}

}  // namespace

Mode parseMode(std::string_view s) {
    if (s == "hybrid") return Mode::Hybrid;
    if (s == "keyword") return Mode::Keyword;
    if (s == "semantic") return Mode::Semantic;
    throw Error("unknown mode \"" + std::string(s) + "\" (use hybrid, keyword or semantic)");
}
const char* modeName(Mode m) { return m == Mode::Hybrid ? "hybrid" : m == Mode::Keyword ? "keyword" : "semantic"; }

bool isWeakMatch(const std::vector<Hit>& hits) {
    return std::none_of(hits.begin(), hits.end(), [](const Hit& h) { return h.semantic >= 0.22 || h.coverage >= 0.5; });
}

SearchEngine::SearchEngine(std::shared_ptr<const Embedder> model, std::shared_ptr<const Index> index, ThreadPool& pool)
    : model_(std::move(model)), index_(std::move(index)), pool_(pool) {
    if (model_ && !(index_->modelDigest() == model_->digest()))
        throw Error("the index was built with a different embedding model; ingest the documents again");
}

std::vector<Hit> SearchEngine::search(const AccessContext& who, std::string_view query, const SearchOptions& opt) const {
    if (query.size() > SearchOptions::kMaxQueryBytes) throw Error("query is too long");
    if (!uni::isValidUtf8(query)) throw Error("query is not valid UTF-8");
    if (query.find_first_not_of(" \t\r\n") == std::string_view::npos) return {};
    std::vector<float> vec;
    if (opt.mode != Mode::Keyword) {
        if (!model_) throw Error("no embedding model loaded");
        vec = model_->embedQuery(query, &pool_);
    }
    return search(AuthorizedView(*index_, who), query, vec, opt);
}

std::vector<Hit> SearchEngine::search(const AuthorizedView& view, std::string_view query, const std::vector<float>& vec,
                                      const SearchOptions& opt) const {
    const auto& shards = view.shards();
    const PreparedQuery prepared = prepareTerms(view, query);
    const double avgLen = view.averageLength();
    if (!vec.empty() && vec.size() != index_->dim()) throw Error("query vector has the wrong dimension");

    std::vector<std::vector<Best>> semantic;
    if (!vec.empty() && opt.mode != Mode::Keyword) semantic = semanticScores(view, vec, pool_);

    const Order byId = [&](const Scored& a, const Scored& b) {
        return shards[a.shard]->doc(a.doc).id < shards[b.shard]->doc(b.doc).id;
    };
    const auto better = [&](const Scored& a, const Scored& b) { return a.score != b.score ? a.score > b.score : byId(a, b); };
    const size_t limit = std::min(opt.limit, SearchOptions::kMaxLimit);
    const auto keepBest = [&](std::vector<Scored>& v) {
        size_t k = std::min(v.size(), limit);
        std::partial_sort(v.begin(), v.begin() + static_cast<ptrdiff_t>(k), v.end(), better);
        v.resize(k);
    };
    const bool byRank = opt.mode == Mode::Hybrid && opt.fusion == Fusion::ReciprocalRank;

    std::vector<std::vector<Scored>> perShard(shards.size());
    pool_.parallelFor(shards.size(), [&, &queryTerms = prepared.terms](size_t s) {
        const Shard& sh = *shards[s];
        std::vector<double> kw, bonus(sh.docCount(), 0.0);
        if (opt.mode != Mode::Semantic) {
            kw = keywordScores(sh, queryTerms, avgLen);
            markNamed(sh, queryTerms, bonus);
        }
        for (uint32_t d = 0; d < sh.docCount(); ++d) {
            Scored r{static_cast<uint32_t>(s), d};
            r.passage = sh.firstPassage(d);
            if (!kw.empty()) r.keyword = kw[d];
            if (!semantic.empty()) {
                float c = semantic[s][d].cosine;
                r.semantic = model_ ? model_->relevance(c) : std::max(0.0f, c);
                r.passage = semantic[s][d].passage;
            }
            if (r.keyword <= 0 && r.semantic < kMinSemantic) continue;
            r.score = byRank ? 0 : weightedScore(r, prepared.ceiling, opt);
            if (bonus[d] > 0) r.score += opt.mode == Mode::Keyword ? prepared.ceiling : bonus[d];
            perShard[s].push_back(r);
        }
        if (!byRank) keepBest(perShard[s]);
    });
    std::vector<Scored> docs;
    for (auto& v : perShard) docs.insert(docs.end(), v.begin(), v.end());
    if (byRank) {
        addReciprocalRanks(docs, &Scored::keyword, 0, byId);
        addReciprocalRanks(docs, &Scored::semantic, kMinSemantic, byId);
    }
    keepBest(docs);

    std::set<std::string> termSet;
    for (auto& t : prepared.terms) termSet.insert(t.text);
    std::vector<Hit> hits;
    for (auto& r : docs) {
        const Shard& sh = *shards[r.shard];
        const Document& d = sh.doc(r.doc);
        Hit h;
        h.id = d.id;
        h.title = d.title;
        h.source = d.source;
        h.level = d.acl.level;
        h.score = r.score;
        h.keyword = r.keyword;
        h.coverage = share(r.keyword, prepared.ceiling);
        h.semantic = semantic.empty() ? 0 : r.semantic;
        if (semantic.empty()) {  // no vector to choose by: take the passage with the most query terms
            size_t most = 0;
            for (size_t p = sh.firstPassage(r.doc); p < sh.firstPassage(r.doc + 1); ++p) {
                const Passage& ps = sh.passage(p);
                std::set<std::string> seen;
                for (Term& t : analyze(std::string_view(d.text).substr(ps.begin, ps.end - ps.begin)))
                    if (termSet.contains(t.text)) seen.insert(std::move(t.text));
                if (seen.size() > most) {
                    most = seen.size();
                    r.passage = p;
                }
            }
        }
        makeSnippet(d, sh.passage(r.passage), termSet, h);
        hits.push_back(std::move(h));
    }
    return hits;
}

}  // namespace vs
