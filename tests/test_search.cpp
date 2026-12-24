#include <cmath>
#include <fstream>

#include "helpers.hpp"

TEST_SUITE_BEGIN("search");

static EmbeddedDocument synthetic(const std::string& id, const std::string& title, const std::string& text) {
    EmbeddedDocument e;
    e.doc = {id, title, "", text, {Level::Public, {"*"}, {}}};
    e.passages = {{0, static_cast<uint32_t>(text.size())}};
    e.vectors = {1, 0};
    return e;
}

TEST_CASE("BM25 matches a hand calculation") {
    ThreadPool pool(1);
    auto index = Index::build({synthetic("a", "t", "apple apple banana"), synthetic("b", "t", "banana cherry"),
                               synthetic("c", "t", "cherry date elder fig")}, 2, Digest{}, pool);
    SearchEngine engine(nullptr, index, pool);
    Policy p = demoPolicy();
    SearchOptions o;
    o.mode = Mode::Keyword;
    auto hits = engine.search(p.actAs("sam.okafor"), "apple", o);
    REQUIRE(hits.size() == 1);
    // Title counts double, so the lengths are 5, 4 and 6 and the average is 5.
    double idf = std::log(1 + (3 - 1 + 0.5) / 1.5), expected = idf * 2 * 2.2 / (2 + 1.2);
    CHECK(hits[0].keyword == doctest::Approx(expected));
    CHECK(hits[0].id == "a");
    CHECK(engine.search(p.actAs("sam.okafor"), "zebra", o).empty());
    CHECK(engine.search(p.actAs("sam.okafor"), "the of and", o).empty());
}

TEST_CASE("inverted index agrees with a brute-force scan") {
    std::mt19937 rng(5);
    std::vector<EmbeddedDocument> docs;
    std::vector<std::map<std::string, uint32_t>> counts(200);
    for (size_t d = 0; d < 200; ++d) {
        std::string text;
        for (size_t n = 1 + rng() % 30; n; --n) {
            std::string w = "k" + std::string(1, static_cast<char>('a' + rng() % 20)) + "q";
            text += w + " ";
            counts[d][w]++;
        }
        docs.push_back(synthetic((d < 10 ? "00" : d < 100 ? "0" : "") + std::to_string(d), "zz", text));
    }
    Shard s({Level::Public, {"*"}, {}}, docs, 2);
    for (char c = 'a'; c < 'a' + 20; ++c) {
        std::string w = std::string("k") + c + "q";
        size_t seen = 0;
        for (auto& p : s.postings(w)) {
            CHECK(counts[p.doc][w] == p.weight);
            ++seen;
        }
        CHECK(seen == static_cast<size_t>(std::count_if(counts.begin(), counts.end(), [&](auto& m) { return m.contains(w); })));
    }
    CHECK(s.postings("absent").empty());
}

struct RealEngine {
    ThreadPool pool{4};
    std::shared_ptr<const Index> index = Index::build(corpus(), model()->dim(), model()->digest(), pool);
    SearchEngine engine{model(), index, pool};
    Policy policy = demoPolicy();
    std::string top(const char* user, const char* q, SearchOptions o = {}) {
        auto h = engine.search(policy.actAs(user), q, o);
        return h.empty() ? "" : h[0].id;
    }
};

TEST_CASE("finds documents by meaning without shared keywords") {
    RealEngine r;
    CHECK(r.top("victoria.reyes", "are we buying another company") == "MD-LEG-070");
    CHECK(r.top("victoria.reyes", "layoffs") == "MD-HR-055");
    CHECK(r.top("omar.haddad", "how much does a senior developer earn") == "MD-HR-053");
    CHECK(r.top("priya.nair", "someone pretended to be a vendor to steal money") == "MD-FIN-062");
}

TEST_CASE("finds exact identifiers in every spelling") {
    RealEngine r;
    for (const char* q : {"AC-1", "ac-01", "AC-1 policy"}) CHECK(r.top("sam.okafor", q) == "NIST-800-53:AC-1");
    CHECK(r.top("maya.chen", "VULN-318") == "MD-SEC-044");
}

TEST_CASE("results are ordered, limited, highlighted and well formed") {
    RealEngine r;
    for (Mode m : {Mode::Hybrid, Mode::Keyword, Mode::Semantic})
        for (Fusion f : {Fusion::Weighted, Fusion::ReciprocalRank}) {
            SearchOptions o;
            o.mode = m;
            o.fusion = f;
            o.limit = 7;
            auto h = r.engine.search(r.policy.actAs("maya.chen"), "report a stolen laptop to security", o);
            CHECK(h.size() == 7);
            for (size_t i = 0; i < h.size(); ++i) {
                if (i) CHECK(h[i - 1].score >= h[i].score);
                uint32_t at = 0;
                for (auto& x : h[i].highlights) {
                    CHECK((x.begin >= at && x.begin < x.end && x.end <= h[i].snippet.size()));
                    at = x.end;
                }
            }
        }
    CHECK(r.engine.search(r.policy.actAs("maya.chen"), "  ", {}).empty());
    CHECK_THROWS_AS(r.engine.search(r.policy.actAs("maya.chen"), std::string(3000, 'a'), {}), Error);
    CHECK_THROWS_AS(r.engine.search(r.policy.actAs("maya.chen"), "\xFF\xFE", {}), Error);
}

TEST_CASE("an index built with another model is refused") {
    ThreadPool pool(1);
    auto index = Index::build({}, model()->dim(), Digest{}, pool);
    CHECK_THROWS_AS(SearchEngine(model(), index, pool), Error);
}

TEST_CASE("ingest adds, updates, reuses vectors and validates") {
    TempDir t;
    Vault::create(t.path / "v", kPass, model()->digest(), model()->dim(), kFastKdf);
    Vault v(t.path / "v", kPass);
    v.updatePolicy(addDemoPolicy);
    ThreadPool pool(2);
    Document a{"a", "Alpha", "", "first text", {Level::Public, {"*"}, {}}}, b{"b", "Beta", "", "second", {Level::Secret, {"hr"}, {}}};
    auto r = ingest(v, *model(), pool, {a, b});
    CHECK((r.added == 2 && r.embedded == 2));
    r = ingest(v, *model(), pool, {a, b});
    CHECK((r.unchanged == 2 && r.embedded == 0));
    a.acl = {Level::Secret, {"finance"}, {}};  // tightening access needs no new vectors
    b.text = "changed";
    r = ingest(v, *model(), pool, {a, b});
    CHECK((r.updated == 2 && r.embedded == 1));
    auto index = v.loadIndex(pool);
    CHECK(AuthorizedView(*index, v.loadPolicy().actAs("sam.okafor")).docCount() == 0);
    b.acl.roles = {"typo"};
    CHECK_THROWS_AS(ingest(v, *model(), pool, {b}), Error);
    CHECK_THROWS_AS(ingest(v, *model(), pool, {a, a}), Error);
    CHECK(v.loadIndex(pool)->docCount() == 2);
}

TEST_CASE("input files with missing or misspelled access fields are refused") {
    TempDir t;
    auto load = [&](const std::string& line) {
        std::ofstream(t.path / "x.jsonl") << line << "\n";
        return loadJsonl(t.path / "x.jsonl");
    };
    CHECK(load(R"({"id":"a","title":"t","text":"x","classification":"PUBLIC","roles":["*"]})").size() == 1);
    CHECK_THROWS_AS(load(R"({"id":"a","title":"t","text":"x","roles":["*"]})"), Error);
    CHECK_THROWS_AS(load(R"({"id":"a","title":"t","text":"x","classification":"PUBLIC"})"), Error);
    CHECK_THROWS_AS(load(R"({"id":"a","title":"t","text":"x","classification":"PUBLIK","roles":["*"]})"), Error);
    CHECK_THROWS_AS(load(R"({"id":"a","title":"t","text":"x","classification":"PUBLIC","roles":["*"],"denyroles":["b"]})"), Error);
    CHECK_THROWS_AS(load("not json"), Error);
}

TEST_CASE("weak results are recognised") {
    Hit unrelated, close, literal;
    unrelated.semantic = 0.1, unrelated.coverage = 0.12;
    close.semantic = 0.3;
    literal.coverage = 0.9;
    CHECK(isWeakMatch({unrelated}));
    CHECK_FALSE(isWeakMatch({unrelated, close}));
    CHECK_FALSE(isWeakMatch({unrelated, literal}));
}

TEST_SUITE_END();
