// The central promise: a user's results are exactly what they would be if the documents they
// may not read did not exist.
#include <map>
#include <set>

#include "helpers.hpp"
#include "text.hpp"

TEST_SUITE_BEGIN("security");

static std::vector<EmbeddedDocument> readableBy(const AccessContext& who) {
    std::vector<EmbeddedDocument> out;
    for (auto& d : corpus())
        if (who.canRead(d.doc.acl)) out.push_back(d);
    return out;
}

TEST_CASE("hidden documents have no influence on results, scores or snippets") {
    ThreadPool pool(4);
    auto full = Index::build(corpus(), model()->dim(), model()->digest(), pool);
    Policy policy = demoPolicy();
    std::vector<std::string> queries = {"Nightjar", "Larkspur", "VULN-318", "are we buying another company", "layoffs",
                                        "salary bands", "ransomware", "Brightwater patent dispute", "password", "AC-1",
                                        "chief executive retire", "default maintenance code"};
    for (auto& u : demoUsers()) {
        AccessContext who = policy.actAs(u.name);
        auto mine = readableBy(who);
        REQUIRE(mine.size() < corpus().size());
        auto only = Index::build(mine, model()->dim(), model()->digest(), pool);
        SearchEngine a(model(), full, pool), b(model(), only, pool);
        for (auto& q : queries)
            for (Mode m : {Mode::Hybrid, Mode::Keyword, Mode::Semantic})
                for (Fusion f : {Fusion::Weighted, Fusion::ReciprocalRank}) {
                    SearchOptions o;
                    o.mode = m;
                    o.fusion = f;
                    o.limit = 100;
                    checkSameHits(a.search(who, q, o), b.search(who, q, o));
                }
    }
}

TEST_CASE("every word that occurs only in hidden documents behaves like a word that does not exist") {
    ThreadPool pool(4);
    auto full = Index::build(corpus(), model()->dim(), model()->digest(), pool);
    Policy policy = demoPolicy();
    SearchEngine engine(model(), full, pool);
    SearchOptions o;
    o.mode = Mode::Keyword;
    for (auto& u : demoUsers()) {
        AccessContext who = policy.actAs(u.name);
        std::set<std::string> visible, hidden;
        for (auto& d : corpus())
            for (auto& t : analyze(d.doc.title + "\n" + d.doc.text)) (who.canRead(d.doc.acl) ? visible : hidden).insert(t.text);
        size_t probed = 0;
        for (auto& w : hidden) {
            bool reachable = false;  // stemming is not idempotent, so check what the probe turns into
            for (auto& t : analyze(w)) reachable |= visible.contains(t.text);
            if (reachable) continue;
            ++probed;
            REQUIRE_MESSAGE(engine.search(who, w, o).empty(), u.name << " " << w);
        }
        CHECK(probed > 100);
    }
}

TEST_CASE("the order of results does not tell what hidden documents say") {
    // The attack of tools/leak_attack.py. The reader adds a page with the word they are curious about and as many equal pages
    // with a made-up word as they can see the real one on. Ranking may only tell the two apart if it counts hidden documents.
    ThreadPool pool(4);
    Policy policy = demoPolicy();
    const auto who = policy.actAs("sam.okafor");
    std::map<std::string, size_t> visible, hidden;
    for (auto& d : corpus()) {
        std::set<std::string> words;
        for (auto& t : analyze(d.doc.title + "\n" + d.doc.text)) words.insert(t.text);
        for (auto& w : words) ++(who.canRead(d.doc.acl) ? visible : hidden)[w];
    }
    auto page = [](std::string id, const std::string& word) {
        EmbeddedDocument e;
        e.doc = {std::move(id), "wwkpt", "", word + " wwkpt", Acl{Level::Public, {"*"}, {}}};
        e.passages = {{0, static_cast<uint32_t>(e.doc.text.size())}};
        e.vectors.assign(model()->dim(), 0);
        return e;
    };
    // One statistic for everybody and forbidden results removed at the end is the same as ranking with every document open.
    auto open = corpus();
    for (auto& d : open) d.doc.acl = Acl{Level::Public, {"*"}, {}};
    SearchOptions o;
    o.mode = Mode::Keyword;
    o.limit = 100;
    size_t probed = 0, naiveTells = 0;
    for (auto& [word, count] : hidden) {
        auto again = analyze(word);  // stemming is not idempotent; the probe has to stay the same word
        if (again.size() != 1 || again[0].text != word || visible[word] > 5) continue;
        if (++probed % 4) continue;
        auto tells = [&](std::vector<EmbeddedDocument> docs) {
            docs.push_back(page("real", word));
            for (size_t i = 0; i <= visible[word]; ++i) docs.push_back(page("fake" + std::to_string(i), "zzqxv"));
            SearchEngine engine(nullptr, Index::build(std::move(docs), model()->dim(), Digest{}, pool), pool);
            double real = -1, fake = -1;
            for (auto& h : engine.search(who, word + " zzqxv", o)) {
                if (h.id == "real") real = h.score;
                if (h.id == "fake0") fake = h.score;
            }
            REQUIRE(real > 0);
            REQUIRE(fake > 0);
            return real != fake;
        };
        CHECK_MESSAGE(!tells(corpus()), word);
        naiveTells += tells(open);
    }
    CHECK(probed > 200);
    CHECK(naiveTells == probed / 4);
}

TEST_CASE("randomized access rules never leak a document") {
    ThreadPool pool(3);
    std::mt19937 rng(99);
    std::vector<std::string> roles = {"a", "b", "c", "d"};
    for (int round = 0; round < 25; ++round) {
        Policy p(KdfParams{8, 1});
        for (auto& r : roles) p.addRole(r);
        std::vector<std::string> mine;
        for (auto& r : roles)
            if (rng() % 2) mine.push_back(r);
        p.addUser("u", "", "a long enough password", static_cast<Level>(rng() % 4), mine);
        AccessContext who = p.actAs("u");
        auto docs = corpus();
        std::vector<EmbeddedDocument> allowed;
        for (auto& d : docs) {
            Acl a;
            a.level = static_cast<Level>(rng() % 4);
            for (auto& r : roles) {
                if (rng() % 3 == 0) a.roles.push_back(r);
                if (rng() % 8 == 0) a.denyRoles.push_back(r);
            }
            d.doc.acl = a;
            if (who.canRead(a)) allowed.push_back(d);
        }
        std::set<std::string> ok;
        for (auto& d : allowed) ok.insert(d.doc.id);
        auto full = Index::build(docs, model()->dim(), model()->digest(), pool);
        auto part = Index::build(allowed, model()->dim(), model()->digest(), pool);
        AuthorizedView view(*full, who);
        CHECK(view.docCount() == ok.size());
        for (auto& d : docs) CHECK((view.find(d.doc.id) != nullptr) == ok.contains(d.doc.id));
        SearchOptions o;
        o.limit = 100;
        for (const char* q : {"security policy for employees", "payment"}) {
            auto h = SearchEngine(model(), full, pool).search(who, q, o);
            for (auto& x : h) REQUIRE(ok.contains(x.id));
            checkSameHits(h, SearchEngine(model(), part, pool).search(who, q, o));
        }
    }
}

TEST_CASE("thousands of access rules answer like one index of what the person may read") {
    constexpr size_t kDim = 16;
    ThreadPool pool(4);
    std::mt19937 rng(17);
    std::normal_distribution<float> noise;
    Policy p(KdfParams{8, 1});
    std::vector<std::string> roles;
    for (int i = 0; i < 400; ++i) p.addRole(roles.emplace_back("r" + std::to_string(i)));
    const auto pick = [&] { return roles[rng() % roles.size()]; };
    std::vector<EmbeddedDocument> docs;
    std::set<Acl> rules;
    for (int i = 0; i < 6000; ++i) {
        EmbeddedDocument e;
        e.doc.id = "d" + std::to_string(i);
        e.doc.title = "note " + std::to_string(rng() % 50);
        for (int w = 0; w < 12; ++w) e.doc.text += "w" + std::to_string(rng() % (1 + rng() % 300)) + " ";
        Acl a{static_cast<Level>(rng() % 4), {pick()}, {}};
        for (int more = static_cast<int>(rng() % 3); more > 0; --more) a.roles.push_back(pick());
        if (rng() % 6 == 0) a.denyRoles.push_back(pick());
        if (rng() % 40 == 0) a.roles.push_back("*");
        a.normalize();
        rules.insert(a);
        e.doc.acl = a;
        e.passages = {{0, static_cast<uint32_t>(e.doc.text.size())}};
        for (size_t k = 0; k < kDim; ++k) e.vectors.push_back(noise(rng));
        const float len = std::sqrt(simd::dot(e.vectors.data(), e.vectors.data(), kDim));
        for (float& f : e.vectors) f /= len;
        docs.push_back(std::move(e));
    }
    const auto full = Index::build(docs, kDim, Digest{}, pool);
    CHECK(full->shardCount() == rules.size());
    CHECK(rules.size() > 4000);
    for (const size_t mine : {size_t{0}, size_t{1}, size_t{30}, size_t{400}}) {
        CAPTURE(mine);
        std::vector<std::string> held;
        for (size_t i = 0; i < mine; ++i) held.push_back(mine == roles.size() ? roles[i] : pick());
        const std::string name = "u" + std::to_string(mine);
        p.addUser(name, "", "a long enough password", mine == 30 ? Level::Confidential : Level::Secret, held);
        const AccessContext who = p.actAs(name);
        std::vector<EmbeddedDocument> allowed;  // one shard, as if nothing else existed
        for (auto& d : docs)
            if (who.canRead(d.doc.acl)) allowed.push_back(d), allowed.back().doc.acl = {Level::Public, {"*"}, {}};
        const auto alone = Index::build(allowed, kDim, Digest{}, pool);
        const AuthorizedView view(*full, who), only(*alone, who);
        REQUIRE(view.docCount() == allowed.size());
        CHECK(view.averageLength() == only.averageLength());
        const SearchEngine a(nullptr, full, pool), b(nullptr, alone, pool);
        for (int q = 0; q < 12; ++q) {
            const std::string text = "w" + std::to_string(rng() % 300) + " w" + std::to_string(rng() % 20) + " note";
            std::vector<float> vec;
            for (size_t k = 0; k < kDim; ++k) vec.push_back(noise(rng));
            SearchOptions o;
            o.limit = 50;
            o.exhaustive = q % 4 == 3;
            o.mode = q % 3 == 0 ? Mode::Keyword : Mode::Hybrid;
            checkSameHits(a.search(view, text, vec, o), b.search(only, text, vec, o));
        }
    }
}

TEST_CASE("the check has teeth: corpus-wide statistics would have leaked") {
    // Same visible documents, different hidden ones. A naive index scores them differently.
    ThreadPool pool(1);
    auto doc = [](const char* id, const char* text, Acl acl) {
        EmbeddedDocument e;
        e.doc = {id, "t", "", text, std::move(acl)};
        e.passages = {{0, static_cast<uint32_t>(e.doc.text.size())}};
        e.vectors = {1, 0};
        return e;
    };
    Acl open{Level::Public, {"*"}, {}}, closed{Level::Secret, {"executive"}, {}};
    std::vector<EmbeddedDocument> a = {doc("1", "merger news", open), doc("2", "lunch menu", open)};
    auto b = a;
    b.push_back(doc("3", "merger merger", closed));
    auto naive = b;
    naive[2].doc.acl = open;
    Policy p = demoPolicy();
    auto who = p.actAs("sam.okafor");
    auto first = [&](std::vector<EmbeddedDocument> d) {
        SearchOptions o;
        o.mode = Mode::Keyword;
        for (auto& h : SearchEngine(nullptr, Index::build(std::move(d), 2, Digest{}, pool), pool).search(who, "merger", o))
            if (h.id == "1") return h.score;
        return -1.0;
    };
    CHECK(first(a) == first(b));
    CHECK(first(a) != first(naive));
}
TEST_SUITE_END();
