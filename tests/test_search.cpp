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
    ThreadPool pool(2);
    Shard s({Level::Public, {"*"}, {}}, docs, 2, pool);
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

TEST_CASE("a rare reference inside a document is found among many similar ones") {
    ThreadPool pool(4);
    std::vector<Document> docs;
    for (int i = 0; i < 60; ++i) {
        Document d;
        d.id = d.title = "note " + std::to_string(i);
        d.text = "Site note. Reference ZX-" + std::to_string(500 + i) + ". Inspect the gate before the carrier arrives. Clean the shelf within " + std::to_string(i + 2) + " days.";
        d.acl = {Level::Public, {"*"}, {}};
        docs.push_back(std::move(d));
    }
    auto index = Index::build(embedAll(std::move(docs), *model(), pool), model()->dim(), model()->digest(), pool);
    SearchEngine engine(model(), index, pool);
    const auto who = demoPolicy().actAs("maya.chen");
    for (int i : {0, 17, 42, 59}) {
        const auto hits = engine.search(who, "What does note ZX-" + std::to_string(500 + i) + " say?");
        REQUIRE(!hits.empty());
        CHECK(hits[0].id == "note " + std::to_string(i));
    }
}
TEST_CASE("a rare number in the question finds the document that states it") {
    RealEngine r;
    const char* q = "Looking to buy a company for 137 million with cash and potential risks involved";
    CHECK(r.top("victoria.reyes", q) == "MD-LEG-070");
    CHECK(r.top("sam.okafor", q) != "MD-LEG-070");  // may not read it
}

TEST_CASE("a name in the middle of a long document is found and shown") {
    ThreadPool pool(4);
    const std::vector<Document> controls = loadJsonl(kRoot / "data/nist/nist.jsonl");
    std::vector<Document> docs(6);
    size_t next = 0;
    for (size_t i = 0; i < docs.size(); ++i) {
        docs[i].id = docs[i].title = "file " + std::to_string(i);
        docs[i].acl = {Level::Public, {"*"}, {}};
        for (size_t k = 0; k < 10; ++next)
            if (const Document& d = controls.at(next); d.text.size() > 200) {
                docs[i].text += d.text + "\n\n";
                if (++k == 5 && i == 5) docs[i].text += "The glass flowers in the hall were made by Leopold Blaschka and his son.\n\n";
                if (k == 9 && i == 2) docs[i].text += "Ask Marta Quintero about the north gate.\n\nThe north gate closes at nine.\n\n";
            }
    }
    auto index = Index::build(embedAll(std::move(docs), *model(), pool), model()->dim(), model()->digest(), pool);
    SearchEngine engine(model(), index, pool);
    const auto who = demoPolicy().actAs("sam.okafor");
    for (auto& [query, file, shown] : {std::tuple{"Blaschka", "file 5", "Blaschka"}, {"leopold blaschka", "file 5", "Blaschka"}, {"Marta Quintero", "file 2", "Quintero"},
                                       {"Who is Marta Quintero?", "file 2", "Quintero"}, {"Which glass flowers are in the hall?", "file 5", "Blaschka"}}) {
        CAPTURE(query);
        Glossary::Match match;
        const auto hits = engine.search(who, query, {}, &match);
        REQUIRE(!hits.empty());
        CHECK(hits[0].id == file);
        CHECK(hits[0].snippet.find(shown) != std::string::npos);
        CHECK_FALSE(isWeakMatch(hits, match));
    }
    CHECK(engine.search(who, "Marta Quintero")[0].words == doctest::Approx(1));
    CHECK(engine.search(who, "Marta Zzyzx")[0].words < 0.9);
}

TEST_CASE("a summary is searched by meaning, shown and stored") {
    ThreadPool pool(2);
    std::vector<EmbeddedDocument> docs;
    for (const char* summary : {"", "What to do when the coffee machine is broken."}) {
        Document d{*summary ? "with" : "without", "Directive 7", "", "Units shall be descaled quarterly.", {Level::Public, {"*"}, {}}, summary};
        docs.push_back(embedDocument(std::move(d), *model()));
    }
    auto built = Index::build(std::move(docs), model()->dim(), model()->digest(), pool);
    auto index = Index::deserialize(built->serialize(), pool);
    SearchEngine engine(model(), index, pool);
    auto h = engine.search(demoPolicy().actAs("sam.okafor"), "my espresso maker does not work", {});
    REQUIRE(h.size() == 1);  // nothing leads to the document without a summary
    CHECK(h[0].id == "with");
    CHECK(h[0].summary == "What to do when the coffee machine is broken.");
    CHECK(h[0].snippet == "Units shall be descaled quarterly.");  // the document's own words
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
                const Document* d = AuthorizedView(r.engine.index(), r.policy.actAs("maya.chen")).find(h[i].id);
                REQUIRE((d && h[i].begin < h[i].end && h[i].end <= d->text.size()));
                // The snippet comes from the passage that the result points to.
                std::string passage = d->text.substr(h[i].begin, h[i].end - h[i].begin), part = h[i].snippet;
                if (part.starts_with("… ")) part.erase(0, std::string("… ").size());
                if (part.ends_with(" …")) part.erase(part.size() - std::string(" …").size());
                CHECK(passage.find(part) != std::string::npos);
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

TEST_CASE("a running import does not hold up a change of rights, and copes with other changes") {
    TempDir t;
    Vault::create(t.path / "v", kPass, model()->digest(), model()->dim(), kFastKdf);
    Vault v(t.path / "v", kPass), other(t.path / "v", kPass);
    v.updatePolicy(addDemoPolicy);
    ThreadPool pool(2);
    const Acl open{Level::Public, {"*"}, {}};
    const Document a{"a", "Alpha", "", "first text", open}, b{"b", "Beta", "", "second text", open};
    int calls = 0;
    // The progress report comes while vectors are computed. Waiting for a lock there would never end.
    const auto r = ingest(v, *model(), pool, {a, b}, [&](size_t, size_t total) {
        CHECK(total == 2);
        if (calls++) return;
        other.updatePolicy([](Policy& p) { p.setDisabled("maya.chen", true); });
        ThreadPool one(1);
        ingest(other, *model(), one, {{"b", "Beta", "", "written meanwhile", open}, {"c", "Gamma", "", "third text", open}});
    });
    CHECK(calls == 2);
    CHECK((r.added == 1 && r.updated == 0));
    CHECK(r.conflicts == std::vector<std::string>{"b"});
    CHECK_THROWS_AS(v.loadPolicy().actAs("maya.chen"), Error);
    const auto index = v.loadIndex(pool);
    CHECK(index->docCount() == 3);
    CHECK(index->extract("b")->doc.text == "written meanwhile");
}

TEST_CASE("a running import does not undo a removal or tighter rights") {
    TempDir t;
    Vault::create(t.path / "v", kPass, model()->digest(), model()->dim(), kFastKdf);
    Vault v(t.path / "v", kPass), other(t.path / "v", kPass);
    v.updatePolicy(addDemoPolicy);
    ThreadPool pool(2);
    const Acl open{Level::Public, {"*"}, {}}, closed{Level::Secret, {"executive"}, {}};
    const auto doc = [&](const char* id, const char* text, const Acl& acl) { return Document{id, "Title", "", text, acl}; };
    ingest(v, *model(), pool, {doc("gone", "one", open), doc("tight", "two", open), doc("same", "three", open)});
    bool first = true;
    const auto meanwhile = [&](const std::function<void()>& what) {
        first = true;
        return [&, what](size_t, size_t) {
            if (std::exchange(first, false)) what();
        };
    };
    const auto r = ingest(v, *model(), pool, {doc("gone", "one!", open), doc("tight", "two!", open), doc("new", "four", open)}, meanwhile([&] {
        ThreadPool one(1);
        other.updateIndex(one, [&](const Index& old) { return old.with({}, {"gone"}, one); });
        ingest(other, *model(), one, {doc("tight", "two", closed)});
    }));
    CHECK((r.added == 1 && r.updated == 0));
    CHECK(r.conflicts == std::vector<std::string>{"gone", "tight"});
    CHECK_FALSE(v.loadIndex(pool)->containsId("gone"));
    CHECK(v.loadIndex(pool)->extract("tight")->doc.acl == closed);

    // Another program changes the model: every other document must survive that.
    ingest(v, *model(), pool, {doc("same", "three", open), doc("last", "five", open)}, meanwhile([&] {
        ThreadPool one(1);
        other.updateIndex(one, [&](const Index& old) { return Index::build(old.exportAll(), old.dim(), Digest{}, one); });
    }));
    const auto index = v.loadIndex(pool);
    CHECK(index->modelDigest() == model()->digest());
    for (const char* id : {"tight", "same", "new", "last"}) CHECK(index->containsId(id));
}

TEST_CASE("changing an index gives the same index as building it afresh") {
    ThreadPool pool(3);
    const size_t dim = model()->dim();
    std::mt19937 rng(11);
    std::map<std::string, EmbeddedDocument> now;
    const auto fresh = [&] {
        std::vector<EmbeddedDocument> all;
        for (auto& [id, e] : now) all.push_back(e);
        return Index::build(std::move(all), dim, model()->digest(), pool);
    };
    auto index = fresh();
    for (int round = 0; round < 40; ++round) {
        std::vector<EmbeddedDocument> put;
        std::set<std::string> gone;
        for (size_t i = 0, n = rng() % 12; i < n; ++i) {
            EmbeddedDocument e = corpus()[rng() % corpus().size()];
            e.doc.id = "D-" + std::to_string(rng() % 40);  // often replaces another document
            if (rng() % 2) e.doc.acl = corpus()[rng() % corpus().size()].doc.acl;
            if (std::any_of(put.begin(), put.end(), [&](auto& p) { return p.doc.id == e.doc.id; })) continue;
            put.push_back(std::move(e));
        }
        for (size_t i = 0, n = rng() % 5; i < n; ++i) {
            const std::string id = "D-" + std::to_string(rng() % 40);
            if (std::none_of(put.begin(), put.end(), [&](auto& p) { return p.doc.id == id; })) gone.insert(id);
        }
        for (auto& id : gone) now.erase(id);
        for (auto& e : put) now.insert_or_assign(e.doc.id, e);
        index = index->with(put, gone, pool);
        const auto want = fresh();
        REQUIRE(index->shardCount() == want->shardCount());
        REQUIRE(index->serialize() == want->serialize());
        for (const char* who : {"maya.chen", "sam.okafor"})
            checkSameHits(SearchEngine(model(), index, pool).search(demoPolicy().actAs(who), "who approves a change"),
                          SearchEngine(model(), want, pool).search(demoPolicy().actAs(who), "who approves a change"));
    }
    const auto twice = corpus()[0];
    CHECK_THROWS_AS(index->with({twice, twice}, {}, pool), Error);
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

TEST_CASE("skipping hopeless documents never changes a result") {
    ThreadPool pool(4);
    // The real corpus, with real questions...
    auto index = Index::build(corpus(), model()->dim(), model()->digest(), pool);
    SearchEngine engine(model(), index, pool);
    auto same = [&](const SearchEngine& e, const AuthorizedView& view, const std::string& text, const std::vector<float>& q) {
        for (Mode mode : {Mode::Hybrid, Mode::Semantic})
            for (size_t limit : {size_t{1}, size_t{10}, size_t{40}}) {
                SearchOptions fast, slow;
                fast.mode = slow.mode = mode;
                fast.limit = slow.limit = limit;
                slow.exhaustive = true;
                checkSameHits(e.search(view, text, q, fast), e.search(view, text, q, slow));
            }
    };
    AuthorizedView all(*index, demoPolicy().actAs("maya.chen"));
    auto questions = nlohmann::json::parse(readTextFile(kRoot / "data/eval/queries.json"));
    for (size_t i = 0; i < questions.size(); i += 8) {
        const std::string text = questions[i]["query"];
        same(engine, all, text, model()->embedQuery(text));
    }
    // ...and vectors made to be difficult: tight clusters, exact ties, zeros and odd sizes.
    std::mt19937 rng(5);
    std::normal_distribution<float> noise;
    for (size_t dim : {size_t{1}, size_t{7}, size_t{33}, size_t{384}}) {
        std::vector<EmbeddedDocument> docs;
        std::vector<float> center(dim);
        for (float& f : center) f = noise(rng);
        for (int i = 0; i < 400; ++i) {
            EmbeddedDocument e;
            e.doc = {"d" + std::to_string(i), "t", "s", "word", {Level::Public, {"*"}, {}}};
            e.passages = {{0, 2}, {2, 4}};
            for (int p = 0; p < 2; ++p) {
                std::vector<float> v = center;
                for (float& f : v) f += (i % 3) * 0.003f * noise(rng);
                float len = std::sqrt(simd::dot(v.data(), v.data(), dim));
                for (float& f : v) f = i % 50 == 0 ? 0 : f / len;
                e.vectors.insert(e.vectors.end(), v.begin(), v.end());
            }
            docs.push_back(std::move(e));
        }
        auto made = Index::build(std::move(docs), dim, Digest{}, pool);
        SearchEngine plain(nullptr, made, pool);
        AuthorizedView view(*made, demoPolicy().actAs("maya.chen"));
        same(plain, view, "", center);
        same(plain, view, "", std::vector<float>(dim));
    }
}

TEST_CASE("8-bit products are exact on both code paths") {
    std::mt19937 rng(6);
    for (size_t n : {size_t{0}, size_t{1}, size_t{31}, size_t{32}, size_t{100}, size_t{768}}) {
        std::vector<int8_t> a(n);
        std::vector<int16_t> b(n);
        int64_t want = 0;
        for (size_t i = 0; i < n; ++i) {
            a[i] = static_cast<int8_t>(static_cast<int>(rng() % 255) - 127);
            b[i] = static_cast<int16_t>(static_cast<int>(rng() % 40001) - 20000);
            want += a[i] * b[i];
        }
        CHECK(simd::dotI8(a.data(), b.data(), n) == want);
        simd::limitTo(simd::Level::Scalar);
        CHECK(simd::dotI8(a.data(), b.data(), n) == want);
        simd::limitTo(simd::Level::Avx512);
    }
}

TEST_CASE("weak results are recognised") {
    Hit unrelated, close, literal;
    unrelated.semantic = 0.1, unrelated.coverage = 0.12;
    close.semantic = 0.3;
    literal.coverage = 0.9;
    CHECK(isWeakMatch({unrelated}));
    CHECK_FALSE(isWeakMatch({unrelated, close}));
    CHECK_FALSE(isWeakMatch({unrelated, literal}));
    Hit named = unrelated;
    named.words = 1;  // every word of the query, once in a long passage
    CHECK_FALSE(isWeakMatch({unrelated, named}));
    Glossary::Match match;
    match.own = 0.05;  // only a glossary entry brought the question close to a document
    CHECK(isWeakMatch({close}, match));
    CHECK_FALSE(isWeakMatch({literal}, match));
}

TEST_SUITE_END();
