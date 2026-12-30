#include "index.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <unordered_map>

#include "serialize.hpp"
#include "text.hpp"

namespace vs {
namespace {

constexpr size_t kPassageTokens = 160;
constexpr size_t kPassageBytes = 4096;  // a word of any length can be a single token
constexpr size_t kTitleTokens = 48;
constexpr uint32_t kIndexVersion = 2;  // 1 had no summaries

// Splits after line breaks and sentence punctuation; ranges cover all non-blank text.
std::vector<Passage> splitSentences(const std::string& t) {
    std::vector<Passage> out;
    auto blank = [&](size_t i) { return t[i] == ' ' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t' || t[i] == '\f'; };
    auto add = [&](size_t b, size_t e) {
        while (b < e && blank(b)) ++b;
        while (e > b && blank(e - 1)) --e;
        if (b < e) out.push_back({static_cast<uint32_t>(b), static_cast<uint32_t>(e)});
    };
    size_t start = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        bool stop = t[i] == '\n' || t[i] == '\f' || ((t[i] == '.' || t[i] == '!' || t[i] == '?' || t[i] == ';') && i + 1 < t.size() &&
                                     blank(i + 1) && i > start + 3);
        if (stop) {
            add(start, i + 1);
            start = i + 1;
        }
    }
    add(start, t.size());
    return out;
}

std::string passageInput(const Document& d, const Passage& p, const WordPiece& tok) {
    std::string title = d.title;
    while (tok.tokenize(title).size() > kTitleTokens) {
        size_t cut = title.find_last_of(' ');
        if (cut == std::string::npos) {
            title.clear();
            break;
        }
        title.resize(cut);
    }
    const std::string body = p.end == 0 ? d.summary : d.text.substr(p.begin, p.end - p.begin);
    return title.empty() ? body : title + ". " + body;
}

}  // namespace

Pages pagesOf(std::string_view text, const Passage& passage) {
    if (passage.end == 0 || passage.end > text.size() || text.find('\f') == std::string_view::npos) return {};
    const auto ends = [&](size_t from, size_t to) {
        return static_cast<uint32_t>(std::count(text.begin() + static_cast<ptrdiff_t>(from), text.begin() + static_cast<ptrdiff_t>(to), '\f'));
    };
    const uint32_t first = 1 + ends(0, passage.begin);
    return {first, first + ends(passage.begin, passage.end)};
}

std::string placeName(std::string_view id, std::string_view text, const Pages& pages) {
    if (pages.first == 0) return "";
    const std::string_view kind = id.substr(std::min(id.rfind('.'), id.size()));
    const auto is = [&](std::string_view wanted) {
        return kind.size() == 5 && std::equal(wanted.begin(), wanted.end(), kind.begin(), [](char a, char b) { return a == (b | 0x20) || a == b; });
    };
    const bool several = pages.last > pages.first;
    if (!is(".xls")) {
        const std::string first = std::to_string(pages.first);
        return std::string(is(".ppt") ? "Slide" : "Page") + (several ? "s " + first + " to " + std::to_string(pages.last) : " " + first);
    }
    const auto sheet = [&](uint32_t number) {  // the first line of a sheet is its name
        size_t at = 0;
        for (uint32_t i = 1; i < number && at < text.size(); ++i) at = std::min(text.find('\f', at), text.size() - 1) + 1;
        at = std::min(text.find_first_not_of('\n', at), text.size());
        return std::string(text.substr(at, std::min(text.find('\n', at), text.size()) - at));
    };
    return several ? "Sheets " + sheet(pages.first) + " to " + sheet(pages.last) : "Sheet " + sheet(pages.first);
}

std::vector<Passage> splitPassages(const std::string& text, const WordPiece& tok, size_t maxTokens) {
    std::vector<std::pair<Passage, size_t>> units;  // pieces with their token counts, each within the limit
    for (const Passage& s : splitSentences(text)) {
        size_t n = tok.tokenize(std::string_view(text).substr(s.begin, s.end - s.begin)).size();
        if (n <= maxTokens && s.end - s.begin <= kPassageBytes) {
            units.push_back({s, n});
            continue;
        }
        // Overlong sentence: cut at spaces, or at character boundaries in unbroken text.
        uint32_t b = s.begin;
        while (b < s.end) {
            uint32_t e = b, good = b;
            size_t goodTokens = 0;
            while (e < s.end) {
                uint32_t limit = std::min<uint32_t>(s.end, e + 64);
                e = limit;
                while (e < s.end && text[e] != ' ' && e < limit + 64) ++e;
                while (e < s.end && (text[e] & 0xC0) == 0x80) ++e;
                size_t t = tok.tokenize(std::string_view(text).substr(b, e - b)).size();
                if ((t > maxTokens || e - b > kPassageBytes) && good > b) break;
                good = e;
                goodTokens = t;
                if (t > maxTokens) break;
            }
            units.push_back({{b, good}, goodTokens});
            b = good;
        }
    }
    const auto near = [&](size_t a, size_t b) { return units[b].first.end - units[a].first.begin <= kPassageBytes; };
    std::vector<Passage> out;
    for (size_t i = 0; i < units.size();) {
        size_t j = i, total = 0;
        while (j < units.size() && (j == i || (total + units[j].second <= maxTokens && near(i, j)))) total += units[j++].second;
        out.push_back({units[i].first.begin, units[j - 1].first.end});
        if (j == units.size()) break;
        // Repeat the last sentence at the start of the next passage when it is short.
        bool overlap = j - i > 1 && units[j - 1].second * 4 <= maxTokens &&
                       units[j - 1].second + units[j].second <= maxTokens && near(j - 1, j);
        i = overlap ? j - 1 : j;
    }
    if (out.empty()) out.push_back({0, 0});  // title-only document
    return out;
}

VectorCache VectorCache::load(const std::filesystem::path& file, const Embedder& model) {
    Bytes raw = readFile(file);
    ByteReader r(raw);
    if (std::memcmp(r.need(8), "VSVECTR1", 8) != 0 || std::memcmp(r.need(32), model.digest().data(), 32) != 0)
        throw Error("the precomputed vectors belong to a different model: " + file.string());
    VectorCache c;
    for (uint32_t i = 0, n = r.count(); i < n; ++i) {
        Digest key;
        std::copy_n(r.need(key.size()), key.size(), key.begin());
        std::vector<float> v(model.dim());
        for (float& f : v) f = static_cast<float>(r.get<int16_t>());
        model.normalize(v);
        c.vectors_.emplace(key, std::move(v));
    }
    return c;
}

void VectorCache::add(std::string_view input, std::vector<float> vector) {
    vectors_.insert_or_assign(blake2b(input), std::move(vector));
}

void VectorCache::add(const EmbeddedDocument& e, const Embedder& model) {
    for (size_t p = 0; p < e.passages.size(); ++p) {
        const auto v = e.vectors.begin() + static_cast<ptrdiff_t>(p * model.dim());
        add(passageInput(e.doc, e.passages[p], model.tokenizer()), {v, v + static_cast<ptrdiff_t>(model.dim())});
    }
}

void VectorCache::save(const std::filesystem::path& file, const Embedder& model) const {
    ByteWriter w;
    for (char c : std::string_view("VSVECTR1")) w.put(c);
    for (uint8_t b : model.digest()) w.put(b);
    w.put(static_cast<uint32_t>(vectors_.size()));
    for (auto& [key, v] : vectors_) {
        for (uint8_t b : key) w.put(b);
        float peak = 0;
        for (float x : v) peak = std::max(peak, std::abs(x));
        for (float x : v) w.put(static_cast<int16_t>(std::lround(x / peak * 32767)));
    }
    writeFileAtomic(file, w.take());
}

const std::vector<float>* VectorCache::find(std::string_view input) const {
    auto it = vectors_.find(blake2b(input));
    return it == vectors_.end() ? nullptr : &it->second;
}

EmbeddedDocument embedDocument(Document doc, const Embedder& model, const VectorCache* cache, ThreadPool* pool) {
    if (doc.text.size() > UINT32_MAX / 2) throw Error("document too large: " + doc.id);
    EmbeddedDocument e;
    e.passages = splitPassages(doc.text, model.tokenizer(), kPassageTokens);
    if (!doc.summary.empty() && e.passages.back().end > 0) e.passages.push_back({0, 0});
    e.vectors.resize(e.passages.size() * model.dim());
    const auto embed = [&](size_t p) {
        const std::string input = passageInput(doc, e.passages[p], model.tokenizer());
        const std::vector<float>* known = cache ? cache->find(input) : nullptr;
        const std::vector<float> v = known ? *known : model.embed(input);
        std::copy(v.begin(), v.end(), e.vectors.begin() + static_cast<ptrdiff_t>(p * model.dim()));
    };
    if (pool) pool->parallelFor(e.passages.size(), embed);
    else for (size_t p = 0; p < e.passages.size(); ++p) embed(p);
    e.doc = std::move(doc);
    return e;
}

Shard::Shard(Acl acl, std::vector<EmbeddedDocument> in, size_t dim, ThreadPool& pool) : acl_(std::move(acl)), dim_(dim) {
    std::sort(in.begin(), in.end(), [](auto& a, auto& b) { return a.doc.id < b.doc.id; });
    struct Words {
        std::unordered_map<std::string, uint32_t> weights;
        uint32_t length = 0;
    };
    std::vector<Words> words(in.size());
    pool.parallelFor(in.size(), [&](size_t i) {
        auto count = [&](std::string_view text, uint32_t w) {
            for (Term& t : analyze(text)) {
                words[i].weights[std::move(t.text)] += w;
                words[i].length += w;
            }
        };
        count(in[i].doc.title, kTitleWeight);
        count(in[i].doc.text, 1);
    });
    std::unordered_map<std::string, std::vector<Posting>> inverted;
    size_t numbers = 0;
    for (auto& e : in) numbers += e.vectors.size();
    vectors_.reserve(numbers);
    for (auto& e : in) {
        auto d = static_cast<uint32_t>(docs_.size());
        if (e.vectors.size() != e.passages.size() * dim) throw Error("vector count mismatch in " + e.doc.id);
        firstPassage_.push_back(passages_.size());
        passages_.insert(passages_.end(), e.passages.begin(), e.passages.end());
        passageDoc_.insert(passageDoc_.end(), e.passages.size(), d);
        vectors_.insert(vectors_.end(), e.vectors.begin(), e.vectors.end());
        e.vectors = {};  // so that they are not all in memory twice

        for (auto& [term, w] : words[d].weights) inverted[term].push_back({d, w});
        length_.push_back(words[d].length);
        totalLength_ += words[d].length;
        docs_.push_back(std::move(e.doc));
    }
    firstPassage_.push_back(passages_.size());

    codes_.resize(vectors_.size());
    coarse_.resize(passages_.size());
    pool.parallelFor(passages_.size(), [&](size_t p) {
        const float* v = vector(p);
        float peak = 0;
        for (size_t i = 0; i < dim; ++i) peak = std::max(peak, std::abs(v[i]));
        const float scale = peak / 127;
        double rest = 0;
        for (size_t i = 0; i < dim; ++i) {
            const long code = scale > 0 ? std::clamp(std::lround(v[i] / scale), -127L, 127L) : 0;
            codes_[p * dim + i] = static_cast<int8_t>(code);
            const double r = static_cast<double>(v[i]) - static_cast<double>(scale) * static_cast<double>(code);
            rest += r * r;
        }
        coarse_[p] = {scale, static_cast<float>(std::sqrt(rest))};
    });

    terms_.reserve(inverted.size());
    for (auto& kv : inverted) terms_.push_back(kv.first);
    std::sort(terms_.begin(), terms_.end());
    termStart_.reserve(terms_.size() + 1);
    for (auto& t : terms_) {
        auto& p = inverted[t];
        termStart_.push_back(postings_.size());
        postings_.insert(postings_.end(), p.begin(), p.end());  // already in document order
    }
    termStart_.push_back(postings_.size());
    slots_.resize(std::bit_ceil(terms_.size() + terms_.size() / 2 + 1));
    for (uint32_t i = 0; i < terms_.size(); ++i) {
        size_t at = hash(terms_[i]) & (slots_.size() - 1);
        while (slots_[at]) at = (at + 1) & (slots_.size() - 1);
        slots_[at] = i + 1;
    }
}

std::span<const Posting> Shard::postings(std::string_view term, uint64_t hash) const {
    for (size_t at = hash & (slots_.size() - 1); slots_[at]; at = (at + 1) & (slots_.size() - 1)) {
        const uint32_t i = slots_[at] - 1;
        if (terms_[i] == term) return std::span(postings_).subspan(termStart_[i], termStart_[i + 1] - termStart_[i]);
    }
    return {};
}

size_t Shard::keywordBytes() const {
    size_t n = postings_.capacity() * sizeof(Posting) + termStart_.capacity() * sizeof(size_t) + slots_.capacity() * sizeof(uint32_t) + terms_.capacity() * sizeof(std::string);
    for (auto& t : terms_)
        if (t.capacity() > 15) n += t.capacity() + 1;  // longer ones are stored outside
    return n;
}

const Document* Shard::find(std::string_view id) const {
    auto it = std::lower_bound(docs_.begin(), docs_.end(), id, [](const Document& d, std::string_view v) { return d.id < v; });
    return it != docs_.end() && it->id == id ? &*it : nullptr;
}

EmbeddedDocument Shard::extract(uint32_t d) const {
    EmbeddedDocument e;
    e.doc = docs_[d];
    auto a = static_cast<ptrdiff_t>(firstPassage_[d]), b = static_cast<ptrdiff_t>(firstPassage_[d + 1]);
    auto dim = static_cast<ptrdiff_t>(dim_);
    e.passages.assign(passages_.begin() + a, passages_.begin() + b);
    e.vectors.assign(vectors_.begin() + a * dim, vectors_.begin() + b * dim);
    return e;
}

std::shared_ptr<const Index> Index::build(std::vector<EmbeddedDocument> docs, size_t dim, const Digest& model,
                                          ThreadPool& pool) {
    std::set<std::string_view> ids;
    for (auto& d : docs)
        if (!ids.insert(d.doc.id).second) throw Error("duplicate document id: " + d.doc.id);
    ids.clear();
    auto index = std::make_shared<Index>(dim, model);
    index->addShards(std::move(docs), pool);
    return index;
}

void Index::addShards(std::vector<EmbeddedDocument> docs, ThreadPool& pool) {
    std::map<Acl, std::vector<EmbeddedDocument>> groups;
    for (auto& d : docs) {
        d.doc.acl.normalize();
        Acl key = d.doc.acl;
        groups[std::move(key)].push_back(std::move(d));
    }
    std::vector<std::pair<const Acl, std::vector<EmbeddedDocument>>*> parts;
    for (auto& g : groups) parts.push_back(&g);
    const size_t before = shards_.size();
    shards_.resize(before + parts.size());
    pool.parallelFor(parts.size(), [&](size_t i) {
        shards_[before + i] = std::make_shared<Shard>(parts[i]->first, std::move(parts[i]->second), dim_, pool);
    });
    // Always in the same order, however the index came about.
    std::sort(shards_.begin(), shards_.end(), [](auto& a, auto& b) { return a->acl() < b->acl(); });
    listRoles();
}

void Index::listRoles() {
    std::map<std::string, std::vector<uint32_t>> found;
    for (uint32_t s = 0; s < shards_.size(); ++s)
        for (auto& role : shards_[s]->acl().roles) found[role].push_back(s);
    byRole_.assign(std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
}

std::shared_ptr<const Index> Index::with(std::vector<EmbeddedDocument> put, const std::set<std::string>& gone,
                                         ThreadPool& pool) const {
    std::set<std::string_view> replaced(gone.begin(), gone.end());
    std::set<Acl> rules;
    for (auto& e : put) {
        e.doc.acl.normalize();
        if (!replaced.insert(e.doc.id).second) throw Error("duplicate document id: " + e.doc.id);
        rules.insert(e.doc.acl);
    }
    auto next = std::make_shared<Index>(dim_, model_);
    std::vector<EmbeddedDocument> kept;
    for (auto& s : shards_) {
        const bool touched = rules.contains(s->acl()) ||
                             std::any_of(replaced.begin(), replaced.end(), [&](auto id) { return s->find(id) != nullptr; });
        if (!touched) {
            next->shards_.push_back(s);
            continue;
        }
        for (uint32_t d = 0; d < s->docCount(); ++d)
            if (!replaced.contains(s->doc(d).id)) kept.push_back(s->extract(d));
    }
    replaced.clear();  // it refers to `put`, which moves now
    kept.insert(kept.end(), std::make_move_iterator(put.begin()), std::make_move_iterator(put.end()));
    next->addShards(std::move(kept), pool);
    return next;
}

size_t Index::docCount() const {
    size_t n = 0;
    for (auto& s : shards_) n += s->docCount();
    return n;
}
size_t Index::keywordBytes() const {
    size_t n = 0;
    for (auto& s : shards_) n += s->keywordBytes();
    return n;
}
size_t Index::passageCount() const {
    size_t n = 0;
    for (auto& s : shards_) n += s->passageCount();
    return n;
}

std::vector<EmbeddedDocument> Index::exportAll() const {
    std::vector<EmbeddedDocument> out;
    out.reserve(docCount());
    for (auto& s : shards_)
        for (uint32_t d = 0; d < s->docCount(); ++d) out.push_back(s->extract(d));
    return out;
}

bool Index::containsId(std::string_view id) const {
    bool found = false;
    for (auto& s : shards_) found |= s->find(id) != nullptr;
    return found;
}

std::optional<EmbeddedDocument> Index::extract(std::string_view id) const {
    for (auto& s : shards_)
        if (const Document* d = s->find(id)) return s->extract(static_cast<uint32_t>(d - &s->doc(0)));
    return std::nullopt;
}

Bytes Index::serialize() const {
    ByteWriter w;
    w.reserve(passageCount() * (dim_ + 512) * sizeof(float));  // the vectors and, as a guess, 2 KB of text each
    w.put(kIndexVersion);
    w.put(static_cast<uint32_t>(dim_));
    for (uint8_t b : model_) w.put(b);
    w.put(static_cast<uint32_t>(docCount()));
    for (auto& s : shards_)
        for (uint32_t d = 0; d < s->docCount(); ++d) {
            const Document& doc = s->doc(d);
            const size_t first = s->firstPassage(d), count = s->firstPassage(d + 1) - first;
            for (auto* f : {&doc.id, &doc.title, &doc.source, &doc.text, &doc.summary}) w.str(*f);
            w.put(static_cast<uint8_t>(doc.acl.level));
            for (auto* list : {&doc.acl.roles, &doc.acl.denyRoles}) {
                w.put(static_cast<uint32_t>(list->size()));
                for (auto& r : *list) w.str(r);
            }
            w.array(std::span(&s->passage(first), count));
            w.array(std::span(s->vector(first), count * dim_));
        }
    return w.take();
}

std::shared_ptr<const Index> Index::deserialize(std::span<const uint8_t> data, ThreadPool& pool) {
    ByteReader r(data);
    const auto version = r.get<uint32_t>();
    if (version < 1 || version > kIndexVersion) throw Error("unsupported index version");
    size_t dim = r.get<uint32_t>();
    if (dim == 0 || dim > 65536) throw Error("corrupt index");
    Digest model;
    std::copy_n(r.need(model.size()), model.size(), model.begin());
    std::vector<EmbeddedDocument> docs(r.count());
    for (auto& e : docs) {
        for (auto* f : {&e.doc.id, &e.doc.title, &e.doc.source, &e.doc.text}) *f = r.str();
        if (version >= 2) e.doc.summary = r.str();
        uint8_t level = r.get<uint8_t>();
        if (level > 3) throw Error("corrupt index");
        e.doc.acl.level = static_cast<Level>(level);
        for (auto* list : {&e.doc.acl.roles, &e.doc.acl.denyRoles}) {
            list->resize(r.count());
            for (auto& s : *list) s = r.str();
        }
        e.passages = r.array<Passage>();
        e.vectors = r.array<float>();
        if (e.passages.empty()) throw Error("corrupt index");
        for (auto& p : e.passages)
            if (p.begin > p.end || p.end > e.doc.text.size()) throw Error("corrupt index");
    }
    if (r.remaining()) throw Error("corrupt index");
    return build(std::move(docs), dim, model, pool);
}

AuthorizedView::AuthorizedView(const Index& index, const AccessContext& who) {
    std::vector<uint32_t> named;
    const auto add = [&](const std::string& role) {
        const auto it = std::lower_bound(index.byRole_.begin(), index.byRole_.end(), role, [](auto& a, auto& r) { return a.first < r; });
        if (it != index.byRole_.end() && it->first == role) named.insert(named.end(), it->second.begin(), it->second.end());
    };
    add("*");
    for (auto& role : who.roles()) add(role);
    std::sort(named.begin(), named.end());
    named.erase(std::unique(named.begin(), named.end()), named.end());
    for (const uint32_t i : named) {
        auto& s = index.shards_[i];
        if (!who.canRead(s->acl())) continue;  // the decision; the list above only saves asking about the rest
        shards_.push_back(s);
        docCount_ += s->docCount();
        totalLength_ += s->totalLength();
    }
}

double AuthorizedView::averageLength() const {
    return docCount_ ? std::max(1.0, static_cast<double>(totalLength_) / static_cast<double>(docCount_)) : 1.0;
}

const Document* AuthorizedView::find(std::string_view id) const {
    const Document* out = nullptr;
    for (auto& s : shards_)
        if (const Document* d = s->find(id)) out = d;
    return out;
}

}  // namespace vs
