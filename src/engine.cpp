#include "engine.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <queue>
#include <set>

#include "evidence.hpp"
#include "text.hpp"

namespace vs {
namespace {

constexpr double kK1 = 1.2, kB = 0.75;
constexpr double kRrfK = 60;
constexpr double kMinSemantic = 0.05;  // weaker semantic matches are noise
constexpr double kNumberBonus = 0.15;  // for a rare number from the question, such as "137 million"
constexpr double kReferenceBonus = 0.3;  // for a rare reference such as "ZX-0412" in the text of a document
constexpr double kWholeBonus = 0.15;   // for a document that contains every word of a name, see PreparedQuery::name
constexpr size_t kFewWords = 3;
constexpr double kPassageWords = 1;    // weight of the question's words, next to its meaning, when choosing a passage
constexpr size_t kRareShare = 200;     // rare: in at most one of this many documents
// The second look: a model that reads question and text together can add at most this much,
// so only documents that close to the best one need it.
constexpr double kSecondLook = 0.1;
constexpr size_t kCandidates = 5;
// Reading for an answer. Chosen on whole libraries made of SQuAD 2.0 articles, see docs/answers.md.
constexpr size_t kRead = 5;             // passages
constexpr double kReadWeight = 0.02;    // added to the score for each point by which the answer beats "none"
constexpr double kReadCap = 15;
constexpr size_t kBlock = 2048;        // vectors per parallel work item
constexpr double kFloatSlack = 1e-5;   // generous allowance for rounding in the exact products

struct Scored {
    uint32_t shard, doc;
    double keyword = 0, semantic = 0, score = 0;
    size_t passage = 0;
};

struct QueryTerm {
    std::string text;
    double count = 0, idf = 0;
    bool identifier = false;
    bool rareNumber = false;
    bool rareReference = false;
    size_t column = 0;  // in PreparedQuery::found
};

// Every statistic comes from the view, i.e. only from documents this user may read. With
// corpus-wide statistics, score changes would reveal words that occur in hidden documents.
struct PreparedQuery {
    std::vector<QueryTerm> terms;  // those that occur in the view
    double ceiling = 0;            // BM25 limit for a document that contains every query term
    double weight = 0;             // of all words of the query, by how rare each is
    bool name = false;             // at most kFewWords and nothing else, such as "Mira Kowalczyk", but not "Who is Mira?"
    std::vector<std::span<const Posting>> found;  // for each shard, one after the other for each term
    size_t columns = 0;
    std::span<const Posting> postings(size_t shard, const QueryTerm& t) const { return found[shard * columns + t.column]; }
};

// Neighbouring shards that are handled together, so that thousands of small ones are not thousands of jobs.
std::vector<std::pair<size_t, size_t>> bundles(const AuthorizedView& view) {
    std::vector<std::pair<size_t, size_t>> out;
    size_t docs = 0;
    for (size_t s = 0; s < view.shards().size(); ++s) {
        if (out.empty() || docs >= kBlock || s - out.back().first >= 256) out.push_back({s, s}), docs = 0;
        out.back().second = s + 1;
        docs += view.shards()[s]->docCount();
    }
    return out;
}

PreparedQuery prepareTerms(const AuthorizedView& view, std::string_view query, const std::vector<std::pair<size_t, size_t>>& parts,
                           ThreadPool& pool) {
    std::map<std::string, QueryTerm> unique;
    std::vector<Term> found = analyze(query);
    const auto standsAlone = [&](const Term& t) {  // not a part of "SC-13"
        return std::none_of(found.begin(), found.end(),
                            [&](const Term& o) { return o.identifier && o.begin <= t.begin && t.end <= o.end; });
    };
    for (Term& t : found) {
        QueryTerm& q = unique[t.text];
        const bool digits = std::all_of(t.text.begin(), t.text.end(), [](char c) { return c >= '0' && c <= '9'; });
        q.rareNumber |= digits && t.text.size() >= 2 && standsAlone(t);
        q.count += 1;
        q.identifier |= t.identifier;
        q.text = std::move(t.text);
    }
    PreparedQuery out;
    out.columns = unique.size();
    out.name = !unique.empty() && unique.size() <= kFewWords;
    for (size_t i = 0; out.name && i < query.size();) {  // a word that analyze() left out, such as "who"
        const size_t at = i;
        if (uni::isAlnum(uni::next(query, i)))
            out.name = std::any_of(found.begin(), found.end(), [&](const Term& t) { return t.begin <= at && at < t.end; });
    }
    out.found.resize(view.shards().size() * out.columns);
    std::vector<std::pair<std::string_view, uint64_t>> wanted;
    for (auto& [text, q] : unique) wanted.emplace_back(text, Shard::hash(text));
    std::vector<std::vector<size_t>> counts(parts.size());
    pool.parallelFor(parts.size(), [&](size_t i) {
        counts[i].resize(out.columns);
        for (size_t s = parts[i].first; s < parts[i].second; ++s)
            for (size_t t = 0; t < wanted.size(); ++t) {
                const auto p = view.shards()[s]->postings(wanted[t].first, wanted[t].second);
                out.found[s * out.columns + t] = p;
                counts[i][t] += p.size();
            }
    });
    const auto n = static_cast<double>(view.docCount());
    size_t column = 0;
    for (auto& [text, q] : unique) {
        size_t df = 0;
        for (auto& c : counts) df += c[column];
        q.column = column++;
        auto d = static_cast<double>(df);
        q.rareNumber = q.rareNumber && df <= std::max<size_t>(1, view.docCount() / kRareShare);
        q.rareReference = q.identifier && df <= std::max<size_t>(3, view.docCount() / kRareShare) &&
                          std::any_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
        q.idf = std::log(1 + (n - d + 0.5) / (d + 0.5));
        out.ceiling += q.count * q.idf * (kK1 + 1);
        out.weight += q.idf;
        if (df > 0) out.terms.push_back(std::move(q));
    }
    return out;
}

void addKeywordScores(const Shard& s, size_t shard, const PreparedQuery& query, double avgLen, double* score) {
    for (auto& t : query.terms)
        for (const Posting& p : query.postings(shard, t)) {
            double tf = p.weight;
            double norm = kK1 * (1 - kB + kB * s.length(p.doc) / avgLen);
            score[p.doc] += t.count * t.idf * tf * (kK1 + 1) / (tf + norm);
        }
}

struct Best {
    float cosine = -2;
    size_t passage = 0;
};

Best bestPassage(const Shard& s, uint32_t doc, const std::vector<float>& q) {
    Best b;
    for (size_t p = s.firstPassage(doc); p < s.firstPassage(doc + 1); ++p) {
        float c = simd::dot(q.data(), s.vector(p), q.size());
        if (c > b.cosine) b = {c, p};
    }
    return b;
}

// Limits between which the similarity of a document's best passage must lie.
struct Range {
    float low = -2, high = -2;
};

// Scans the 8-bit vectors, a quarter of the memory traffic of an exact scan. By the
// Cauchy-Schwarz inequality, a rounding error of length e changes a product with q by at most
// |q| * e, which gives limits that cannot be wrong. Only documents whose upper limit reaches
// the results need an exact comparison. The result has an entry for each document, shard after shard.
std::vector<Range> similarityRanges(const AuthorizedView& view, const std::vector<size_t>& firstDoc, const std::vector<float>& q, ThreadPool& pool) {
    float peak = 0;
    for (float f : q) peak = std::max(peak, std::abs(f));
    // The largest codes for which the integer sum cannot overflow.
    const double most = std::min(32767.0, std::floor(2147483647.0 / (128.0 * static_cast<double>(q.size()))));
    const double step = peak > 0 ? peak / most : 1;
    std::vector<int16_t> codes(q.size());
    double norm = 0, rest = 0;
    for (size_t i = 0; i < q.size(); ++i) {
        codes[i] = static_cast<int16_t>(std::lround(q[i] / step));
        const double kept = step * codes[i], lost = q[i] - kept;
        norm += kept * kept;
        rest += lost * lost;
    }
    norm = std::sqrt(norm);
    rest = std::sqrt(rest);

    struct Block {
        size_t shard, begin, end;
    };
    std::vector<Block> blocks;
    std::vector<size_t> jobs;  // the first block of each
    std::vector<Range> ranges(firstDoc.back());
    size_t open = kBlock;  // passages in the last job
    for (size_t s = 0; s < view.shards().size(); ++s) {
        const Shard& sh = *view.shards()[s];
        // Cut only between documents, so no two threads write the same entry.
        for (uint32_t d = 0; d < sh.docCount();) {
            size_t b = sh.firstPassage(d);
            uint32_t e = d;
            while (e < sh.docCount() && sh.firstPassage(e) - b < kBlock) ++e;
            if (open >= kBlock) jobs.push_back(blocks.size()), open = 0;
            blocks.push_back({s, b, sh.firstPassage(e)});
            open += sh.firstPassage(e) - b;
            d = e;
        }
    }
    jobs.push_back(blocks.size());
    pool.parallelFor(jobs.size() - 1, [&](size_t job) {
      for (size_t i = jobs[job]; i < jobs[job + 1]; ++i) {
        const Block& k = blocks[i];
        const Shard& sh = *view.shards()[k.shard];
        for (size_t p = k.begin; p < k.end; ++p) {
            const Coarse& c = sh.coarse(p);
            const double about = step * c.scale * simd::dotI8(sh.codes(p), codes.data(), codes.size());
            const double length = c.scale * 127 * std::sqrt(static_cast<double>(q.size()));  // at least that of the vector
            const double margin = (norm + rest) * c.error + rest * length + kFloatSlack * (1 + norm) * (1 + length);
            Range& r = ranges[firstDoc[k.shard] + sh.passageDoc(p)];
            r.low = std::max(r.low, static_cast<float>(about - margin));
            r.high = std::max(r.high, static_cast<float>(about + margin));
        }
      }
    });
    return ranges;
}

// Someone who types "AC-2" wants the document called AC-2, not one that merely cites it.
void markNamed(const Shard& s, size_t shard, const PreparedQuery& query, double* bonus) {
    for (auto& t : query.terms) {
        if (!t.identifier) continue;
        for (const Posting& p : query.postings(shard, t))
            for (const Term& w : analyze(s.doc(p.doc).title))
                if (w.identifier && w.text == t.text) bonus[p.doc] = 1;
    }
}

// Numbers and references mean little to the language models, so a rare one that matches gets extra weight.
void markNumbers(size_t shard, const PreparedQuery& query, double* bonus) {
    for (auto& t : query.terms)
        if (t.rareNumber || t.rareReference)
            for (const Posting& p : query.postings(shard, t))
                bonus[p.doc] = std::max(bonus[p.doc], t.rareReference ? kReferenceBonus : kNumberBonus);
}

// Someone who types only a name wants the documents that contain it, before others that are merely similar in meaning.
void markWhole(size_t shard, const PreparedQuery& query, double* bonus) {
    if (!query.name || query.terms.size() < query.columns) return;
    const auto rarest = std::min_element(query.terms.begin(), query.terms.end(), [](auto& a, auto& b) { return a.idf > b.idf; });
    for (const Posting& p : query.postings(shard, *rarest)) {
        const bool all = std::all_of(query.terms.begin(), query.terms.end(), [&](const QueryTerm& t) {
            const auto list = query.postings(shard, t);
            const auto at = std::lower_bound(list.begin(), list.end(), p.doc, [](const Posting& a, uint32_t doc) { return a.doc < doc; });
            return at != list.end() && at->doc == p.doc;
        });
        if (all) bonus[p.doc] = std::max(bonus[p.doc], kWholeBonus);
    }
}

double share(double keyword, double ceiling) { return ceiling > 0 ? keyword / ceiling : 0; }

double weightedScore(double keyword, double semantic, double keywordCeiling, const SearchOptions& opt) {
    if (opt.mode == Mode::Keyword) return keyword;
    if (opt.mode == Mode::Semantic) return semantic;
    // Both parts are on an absolute 0..1 scale. Dividing by the best result instead would
    // turn one shared common word into a "perfect" keyword match.
    return opt.semanticWeight * semantic + (1 - opt.semanticWeight) * share(keyword, keywordCeiling);
}

// The share of the query's words that a text contains, counted by how rare they are.
double wordsIn(std::string_view text, const PreparedQuery& query) {
    std::set<std::string_view> seen;
    double sum = 0;
    const std::vector<Term> found = analyze(text);
    for (const Term& t : found)
        for (auto& q : query.terms)
            if (t.text == q.text && seen.insert(q.text).second) sum += q.idf;
    return query.weight > 0 ? sum / query.weight : 0;
}

using Order = std::function<bool(const Scored&, const Scored&)>;

void addReciprocalRanks(std::vector<Scored>& docs, double Scored::*field, double floor, const Order& byId) {
    std::sort(docs.begin(), docs.end(), [&](const Scored& a, const Scored& b) {
        return a.*field != b.*field ? a.*field > b.*field : byId(a, b);
    });
    for (size_t r = 0; r < docs.size() && docs[r].*field > floor; ++r)
        docs[r].score += 1 / (kRrfK + static_cast<double>(r) + 1);
}

// Picks the stretch of the passage covering the most distinct query terms, or the one around the answer.
void makeSnippet(const Document& d, const Passage& p, const std::set<std::string>& terms, Hit& hit) {
    constexpr size_t kLength = 280;
    hit.highlights.clear();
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
    const size_t first = hit.answerBegin - p.begin, last = hit.answerEnd - p.begin;  // only used if answered
    if (hit.answered() && (first < begin + 10 || last + 10 > begin + kLength)) {
        const size_t room = kLength > last - first ? (kLength - (last - first)) / 2 : 0;
        begin = first > room ? first - room : 0;
    }
    if (text.size() <= kLength) begin = 0;
    else begin = std::min(begin, text.size() - kLength);
    if (begin > 0) {
        size_t sp = text.find_first_of(" \n", begin);
        if (sp != std::string_view::npos && sp < begin + 40 && !(hit.answered() && sp >= first)) begin = sp + 1;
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
    std::replace(hit.snippet.begin(), hit.snippet.end(), '\f', '\n');
    // The page of the answer, of the marked words, or of the whole snippet if there are none.
    size_t from = end, to = begin;
    if (hit.answered() && first < end) {
        const size_t stop = std::min(last, end);
        hit.highlights.push_back({static_cast<uint32_t>(first - begin + lead.size()), static_cast<uint32_t>(stop - begin + lead.size()), true});
        std::erase_if(found, [&](const Term& t) { return t.begin < stop && t.end > first; });
    }
    for (auto& t : found) {
        if (t.begin < begin || t.end > end) continue;
        from = std::min<size_t>(from, t.begin);
        to = std::max<size_t>(to, t.end);
        auto b = static_cast<uint32_t>(t.begin - begin + lead.size()), e = static_cast<uint32_t>(t.end - begin + lead.size());
        if (!hit.highlights.empty() && !hit.highlights.back().answer && b < hit.highlights.back().end)
            hit.highlights.back().end = std::max(hit.highlights.back().end, e);
        else
            hit.highlights.push_back({b, e});
    }
    std::sort(hit.highlights.begin(), hit.highlights.end(), [](const Highlight& a, const Highlight& b) { return a.begin < b.begin; });
    if (from >= to) from = begin, to = end;
    if (hit.answered()) from = first, to = last;
    hit.pages = pagesOf(d.text, {p.begin + static_cast<uint32_t>(from), p.begin + static_cast<uint32_t>(to)});
    hit.place = placeName(d.id, d.text, hit.pages);
}

// What a reader would call the document. A file is known by its path only: "Travel rules" for "HR/Travel_rules.pdf".
std::string spokenName(const Document& d) {
    if (d.title != d.id) return d.title;
    std::string name = d.id.substr(d.id.rfind('/') + 1);
    if (const auto dot = name.rfind('.'); dot != std::string::npos && dot > 0) name.resize(dot);
    std::replace(name.begin(), name.end(), '_', ' ');
    return name;
}

// Rows of tables are written "Laptop: Price: $1,200, Delivery: 3 days." (office.cpp). The end of what names the line that
// begins at `at`, or npos if it is not such a row. `columns` asks for named columns too, which running text hardly has.
size_t rowName(std::string_view text, size_t at, bool columns) {
    const std::string_view line = text.substr(at, text.find('\n', at) - at);
    const size_t colon = line.find(": ");
    if (colon == 0 || colon > 60 || (columns && line.find(": ", colon + 1) == std::string_view::npos)) return std::string_view::npos;
    return at + colon;
}

// The row whose name is in the question, as a range of the text. The longest name wins, and rows of the same name that
// follow each other belong together.
std::pair<size_t, size_t> rowAskedFor(std::string_view text, const std::set<std::string>& asked) {
    std::pair<size_t, size_t> best{0, 0};
    size_t most = 0;
    std::string_view bestName;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        if (const size_t colon = rowName(text, at, false); colon != std::string_view::npos) {
            const std::string_view name = text.substr(at, colon - at);
            const auto terms = analyze(name);
            const bool all = !terms.empty() && std::all_of(terms.begin(), terms.end(), [&](const Term& t) { return asked.contains(t.text); });
            if (all && name == bestName && best.second + 1 == at) best.second = end;
            else if (all && terms.size() > most) {
                best = {at, end};
                bestName = name;
                most = terms.size();
            }
        }
        at = end + 1;
    }
    return best;
}

}  // namespace

Mode parseMode(std::string_view s) {
    if (s == "hybrid") return Mode::Hybrid;
    if (s == "keyword") return Mode::Keyword;
    if (s == "semantic") return Mode::Semantic;
    throw Error("unknown mode \"" + std::string(s) + "\" (use hybrid, keyword or semantic)");
}
const char* modeName(Mode m) { return m == Mode::Hybrid ? "hybrid" : m == Mode::Keyword ? "keyword" : "semantic"; }

bool isWeakMatch(const std::vector<Hit>& hits, const Glossary::Match& match) {
    constexpr double kEnough = 0.19;
    return std::none_of(hits.begin(), hits.end(),
                        [&](const Hit& h) { return (h.semantic >= kEnough && match.own >= kEnough) || h.coverage >= 0.5 || h.words >= 0.999; });
}

SearchEngine::SearchEngine(std::shared_ptr<const Embedder> model, std::shared_ptr<const Index> index, ThreadPool& pool)
    : model_(std::move(model)), index_(std::move(index)), pool_(pool) {
    if (model_ && !(index_->modelDigest() == model_->digest()))
        throw Error("the index was built with a different embedding model; ingest the documents again");
}

std::vector<Hit> SearchEngine::search(const AccessContext& who, std::string_view query, const SearchOptions& opt,
                                      Glossary::Match* match) const {
    if (query.size() > SearchOptions::kMaxQueryBytes) throw Error("query is too long");
    if (!uni::isValidUtf8(query)) throw Error("query is not valid UTF-8");
    bool words = false;
    for (size_t i = 0; i < query.size();) words |= uni::isAlnum(uni::next(query, i));
    if (!words) return {};
    const AuthorizedView view(*index_, who);
    std::vector<float> vec;
    if (opt.mode != Mode::Keyword) vec = questionVector(view, query, match);
    return search(view, query, vec, opt);
}

std::vector<float> SearchEngine::questionVector(const AuthorizedView& view, std::string_view query,
                                                Glossary::Match* match) const {
    if (!model_) throw Error("no embedding model loaded");
    std::vector<float> vec = model_->embedQuery(query, &pool_);
    if (!model_->glossary()) return vec;
    Glossary::Match m = model_->glossary()->closest(vec, *model_);
    SearchOptions nearest;
    nearest.mode = Mode::Semantic;
    nearest.limit = 1;
    const auto hits = search(view, {}, vec, nearest);
    m.own = hits.empty() ? 0 : hits[0].semantic;
    Glossary::link(vec, m, m.own);
    if (match) *match = m;
    return vec;
}

std::vector<Hit> SearchEngine::search(const AuthorizedView& view, std::string_view query, const std::vector<float>& vec,
                                      const SearchOptions& opt) const {
    const auto& shards = view.shards();
    const auto parts = bundles(view);
    std::vector<size_t> firstDoc{0};  // documents are numbered through, shard after shard
    for (auto& s : shards) firstDoc.push_back(firstDoc.back() + s->docCount());
    const PreparedQuery prepared = prepareTerms(view, query, parts, pool_);
    const double avgLen = view.averageLength();
    if (!vec.empty() && vec.size() != index_->dim()) throw Error("query vector has the wrong dimension");

    const bool useVectors = !vec.empty() && opt.mode != Mode::Keyword;

    const Order byId = [&](const Scored& a, const Scored& b) {
        return shards[a.shard]->doc(a.doc).id < shards[b.shard]->doc(b.doc).id;
    };
    const auto better = [&](const Scored& a, const Scored& b) { return a.score != b.score ? a.score > b.score : byId(a, b); };
    const bool byRank = opt.mode == Mode::Hybrid && opt.fusion == Fusion::ReciprocalRank;
    const PairModel* judge = opt.secondLook && useVectors && opt.mode == Mode::Hybrid && !byRank && opt.limit > 0 && model_ ? model_->secondLook() : nullptr;
    const size_t wanted = std::min(opt.limit, SearchOptions::kMaxLimit);
    const size_t limit = judge ? std::max(wanted, kCandidates) : wanted;
    const auto keepBest = [&](std::vector<Scored>& v) {
        size_t k = std::min(v.size(), limit);
        std::partial_sort(v.begin(), v.begin() + static_cast<ptrdiff_t>(k), v.end(), better);
        v.resize(k);
    };
    // Ranks need every similarity; scores only those that can reach the results.
    const bool skipHopeless = useVectors && !byRank && !opt.exhaustive;
    std::vector<Range> ranges;
    if (skipHopeless) ranges = similarityRanges(view, firstDoc, vec, pool_);

    const auto relevance = [&](float dot) { return model_ ? model_->relevance(dot) : std::max(0.0, static_cast<double>(dot)); };
    // The score is a non-decreasing function of `semantic`, so limits on one give limits on the other.
    constexpr double kNoMatch = -1;
    const auto score = [&](double keyword, double semantic, double bonus) {
        if (keyword <= 0 && semantic < kMinSemantic) return kNoMatch;
        double r = byRank ? 0 : weightedScore(keyword, semantic, prepared.ceiling, opt);
        if (bonus > 0) r += opt.mode == Mode::Keyword ? prepared.ceiling : bonus;
        return r;
    };

    std::vector<double> words(firstDoc.back()), bonus(firstDoc.back());
    std::vector<std::vector<double>> guaranteed(parts.size());  // the best certain scores in each part, at most `limit`
    pool_.parallelFor(parts.size(), [&](size_t i) {
        if (opt.mode != Mode::Semantic)
            for (size_t s = parts[i].first; s < parts[i].second; ++s) {
                addKeywordScores(*shards[s], s, prepared, avgLen, &words[firstDoc[s]]);
                markNamed(*shards[s], s, prepared, &bonus[firstDoc[s]]);
                if (opt.mode == Mode::Hybrid && !byRank) {
                    markNumbers(s, prepared, &bonus[firstDoc[s]]);
                    markWhole(s, prepared, &bonus[firstDoc[s]]);
                }
            }
        if (!skipHopeless || limit == 0) return;
        std::priority_queue<double, std::vector<double>, std::greater<>> top;
        for (size_t d = firstDoc[parts[i].first]; d < firstDoc[parts[i].second]; ++d) {
            const double low = score(words[d], relevance(ranges[d].low), bonus[d]);
            if (low == kNoMatch || (top.size() == limit && low <= top.top())) continue;
            if (top.size() == limit) top.pop();
            top.push(low);
        }
        for (; !top.empty(); top.pop()) guaranteed[i].push_back(top.top());
    });
    double needed = kNoMatch;  // `limit` documents are certain to score at least this
    if (skipHopeless && limit > 0) {
        std::vector<double> lowest;
        for (auto& g : guaranteed) lowest.insert(lowest.end(), g.begin(), g.end());
        if (lowest.size() >= limit) {
            const auto nth = lowest.begin() + static_cast<ptrdiff_t>(limit - 1);
            std::nth_element(lowest.begin(), nth, lowest.end(), std::greater<>());
            needed = *nth;
        }
    }

    const size_t total = firstDoc.back();
    std::vector<std::vector<Scored>> perBlock((total + kBlock - 1) / kBlock);
    pool_.parallelFor(perBlock.size(), [&](size_t i) {
        const size_t end = std::min(total, (i + 1) * kBlock);
        auto s = static_cast<uint32_t>(std::upper_bound(firstDoc.begin(), firstDoc.end(), i * kBlock) - firstDoc.begin() - 1);
        for (size_t at = i * kBlock; at < end; ++at) {
            while (at >= firstDoc[s + 1]) ++s;
            const Shard& sh = *shards[s];
            const auto d = static_cast<uint32_t>(at - firstDoc[s]);
            if (skipHopeless) {
                const double high = score(words[at], relevance(ranges[at].high), bonus[at]);
                if (high == kNoMatch || high < needed) continue;
            }
            Scored r{s, d};
            r.passage = sh.firstPassage(d);
            r.keyword = words[at];
            if (useVectors) {
                const Best b = bestPassage(sh, d, vec);
                r.semantic = relevance(b.cosine);
                r.passage = b.passage;
            }
            r.score = score(r.keyword, r.semantic, bonus[at]);
            if (r.score != kNoMatch) perBlock[i].push_back(r);
        }
        if (!byRank) keepBest(perBlock[i]);
    });
    std::vector<Scored> docs;
    for (auto& v : perBlock) docs.insert(docs.end(), v.begin(), v.end());
    if (byRank) {
        addReciprocalRanks(docs, &Scored::keyword, 0, byId);
        addReciprocalRanks(docs, &Scored::semantic, kMinSemantic, byId);
    }
    keepBest(docs);
    const auto choosePassages = [&] {
        // Which passage of a document to show. The language models know nothing about rare names and numbers, so in a long
        // document the words of the question count as well.
        if (!useVectors || opt.mode != Mode::Hybrid || prepared.terms.empty()) return;
        struct Choice {
            size_t doc, passage;
            double score = 0;
        };
        std::vector<Choice> choices;
        for (size_t i = 0; i < docs.size(); ++i) {
            const Shard& sh = *shards[docs[i].shard];
            const size_t first = sh.firstPassage(docs[i].doc), end = sh.firstPassage(docs[i].doc + 1);
            if (docs[i].keyword > 0 && end - first > 1)
                for (size_t p = first; p < end; ++p)
                    if (sh.passage(p).end > 0) choices.push_back({i, p});
        }
        pool_.parallelFor(choices.size(), [&](size_t i) {
            Choice& c = choices[i];
            const Shard& sh = *shards[docs[c.doc].shard];
            const Passage& p = sh.passage(c.passage);
            c.score = relevance(simd::dot(vec.data(), sh.vector(c.passage), vec.size())) +
                      kPassageWords * wordsIn(std::string_view(sh.doc(docs[c.doc].doc).text).substr(p.begin, p.end - p.begin), prepared);
        });
        std::vector<double> best(docs.size(), -1);
        for (auto& c : choices)
            if (c.score > best[c.doc]) best[c.doc] = c.score, docs[c.doc].passage = c.passage;
    };
    // The second look reads the passage closest in meaning. Only for a name, and where an answer is looked for, the one shown.
    const bool showFirst = opt.read || prepared.name;
    if (showFirst) choosePassages();
    if (judge) {
        size_t n = 0;
        while (n < std::min(docs.size(), kCandidates) && docs[n].score > docs[0].score - kSecondLook) ++n;
        if (n > 1) {
            std::vector<std::string> texts;
            for (size_t i = 0; i < n; ++i) {
                const Shard& sh = *shards[docs[i].shard];
                const Document& d = sh.doc(docs[i].doc);
                Passage p = sh.passage(docs[i].passage);
                if (p.end == 0) p = sh.passage(sh.firstPassage(docs[i].doc));
                texts.push_back(d.title + ". " + d.summary + " " + d.text.substr(p.begin, p.end - p.begin));
            }
            const std::vector<double> answers = judge->answers(query, texts, &pool_);
            for (size_t i = 0; i < n; ++i) docs[i].score += kSecondLook * answers[i];
        }
        keepBest(docs);
    }
    if (docs.size() > wanted) docs.resize(wanted);
    if (!showFirst) choosePassages();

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
        h.summary = d.summary;
        h.level = d.acl.level;
        h.score = r.score;
        h.keyword = r.keyword;
        h.coverage = share(r.keyword, prepared.ceiling);
        h.semantic = useVectors ? r.semantic : 0;
        if (!useVectors || sh.passage(r.passage).end == 0) {
            // No vector to choose by, or the summary fits best: show the passage with the most query terms.
            size_t most = 0;
            r.passage = sh.firstPassage(r.doc);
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
        h.begin = sh.passage(r.passage).begin;
        h.end = sh.passage(r.passage).end;
        h.words = wordsIn(d.title + "\n" + d.text.substr(h.begin, h.end - h.begin), prepared);
        makeSnippet(d, sh.passage(r.passage), termSet, h);
        hits.push_back(std::move(h));
    }
    if (opt.read && judge && model_->answers() && asksForFact(query)) {
        const size_t n = std::min(hits.size(), kRead);
        std::vector<std::string> texts;
        std::vector<size_t> names;
        // Next to a passage, the row of a table that the question names is read alone: in a long table, the model takes
        // values from the rows around it.
        std::vector<std::pair<size_t, size_t>> rows;  // the hit and where the row begins, for texts from n on
        const auto passage = [&](size_t i) {
            return std::string_view(shards[docs[i].shard]->doc(docs[i].doc).text).substr(hits[i].begin, hits[i].end - hits[i].begin);
        };
        const auto read = [&](size_t i, std::string_view text) {
            const std::string name = spokenName(shards[docs[i].shard]->doc(docs[i].doc)) + ". ";
            names.push_back(name.size());
            texts.push_back(name + std::string(text));
        };
        for (size_t i = 0; i < n; ++i) read(i, passage(i));
        for (size_t i = 0; i < n; ++i)
            if (const auto [begin, end] = rowAskedFor(passage(i), termSet); end > begin) {
                rows.emplace_back(i, begin);
                read(i, passage(i).substr(begin, end - begin));
            }
        const auto answers = model_->answers()->find(query, texts, names, &pool_);
        const auto take = [&](Hit& h, size_t text, size_t from) {
            h.margin = answers[text].margin;
            h.answerBegin = h.begin + static_cast<uint32_t>(from) + answers[text].begin - static_cast<uint32_t>(names[text]);
            h.answerEnd = h.begin + static_cast<uint32_t>(from) + answers[text].end - static_cast<uint32_t>(names[text]);
        };
        for (size_t i = 0; i < n; ++i) {
            hits[i].read = true;
            take(hits[i], i, 0);
        }
        for (size_t k = 0; k < rows.size(); ++k) {
            const auto [i, begin] = rows[k];
            const std::string_view text = passage(i);
            const size_t at = hits[i].answerBegin - hits[i].begin, line = text.rfind('\n', at) + 1;  // 0 without one
            const bool other = hits[i].answerEnd > hits[i].answerBegin && line != begin && rowName(text, line, true) != std::string_view::npos;
            if (other || answers[n + k].margin > hits[i].margin) take(hits[i], n + k, begin);
            const size_t from = hits[i].answerBegin - hits[i].begin, to = hits[i].answerEnd - hits[i].begin;
            hits[i].fromRow = to > from && from >= begin && to <= begin + texts[n + k].size() - names[n + k];
        }
        for (size_t i = 0; i < n; ++i) {
            Hit& h = hits[i];
            h.score += kReadWeight * std::clamp(h.margin, 0.0, kReadCap);
            if (h.answered()) makeSnippet(shards[docs[i].shard]->doc(docs[i].doc), {h.begin, h.end}, termSet, h);
        }
        std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.score > b.score; });
    }
    return hits;
}

}  // namespace vs
