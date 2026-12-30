#include <cmath>
#include <random>

#include "helpers.hpp"

TEST_SUITE_BEGIN("embedder");

// The golden files were produced by the reference tokenizer and a plain NumPy BERT that rounds
// weights and inputs as the engine does (tools/convert_model.py).
static nlohmann::json golden(const fs::path& modelFile) {
    return nlohmann::json::parse(readTextFile(kRoot / "tests/golden" / modelFile.stem().concat(".json")));
}
static const char* const kModels[] = {"models/leaf-ir.vsm", "models/leaf-mt.vsm"};

TEST_CASE("tokenizer and embeddings match the reference implementation") {
    for (const char* file : kModels) {
        Encoder enc(kRoot / file);
        for (auto& c : golden(file)) {
            const std::string text = c["text"];
            CAPTURE(text);
            auto ids = enc.tokenizer().tokenize(text);
            if (ids.size() > 254) ids.resize(254);
            ids.insert(ids.begin(), enc.tokenizer().cls());
            ids.push_back(enc.tokenizer().sep());
            CHECK(ids == c["ids"].get<std::vector<int32_t>>());
            auto got = enc.embed(text);
            auto want = c["embedding"].get<std::vector<float>>();
            REQUIRE(got.size() == want.size());
            // The last bit of a float decides how some inputs round, so a small distance remains.
            CHECK(simd::dot(got.data(), want.data(), got.size()) > 0.997f);
            CHECK(std::abs(simd::dot(got.data(), got.data(), got.size()) - 1) < 1e-5f);
        }
    }
}

TEST_CASE("the second-look model matches the reference implementation") {
    REQUIRE(model()->secondLook());
    ThreadPool pool(3);
    for (auto& c : golden("models/second-look.pair")) {
        CAPTURE(c.dump().substr(0, 80));
        const std::string question = c["question"], text = c["text"];
        const double got = model()->secondLook()->answers(question, {text})[0];
        CHECK(std::abs(got - c["answers"].get<double>()) < 0.03);
        // Neither the texts judged at the same time nor the number of threads changes a bit.
        for (ThreadPool* p : {static_cast<ThreadPool*>(nullptr), &pool}) {
            const auto many = model()->secondLook()->answers(question, {"", "Another text.", text, question + text, text}, p);
            REQUIRE(many.size() == 5);
            CHECK(many[2] == got);
            CHECK(many[4] == got);
        }
    }
    TempDir t;
    Bytes b = readFile(kRoot / "models/second-look.pair");
    writeFileAtomic(t.path / "short", std::span(b).first(b.size() - 1));
    CHECK_THROWS_AS(PairModel(t.path / "short"), Error);
    CHECK_THROWS_AS(PairModel(kRoot / "models/leaf-ir.vsm"), Error);
}

TEST_CASE("the answer model matches the reference implementation") {
    REQUIRE(model()->answers());
    ThreadPool pool(3);
    for (auto& c : golden("models/answer.span")) {
        CAPTURE(c.dump().substr(0, 80));
        const std::string question = c["question"], text = c["text"];
        const auto got = model()->answers()->find(question, {text}, {0})[0];
        CHECK(text.substr(got.begin, got.end - got.begin) == c["answer"].get<std::string>());
        const double wanted = c["margin"];
        // Over 400 questions, rounding alone moved the margin by 0.6 (standard deviation) from one instruction set to another.
        CHECK(std::abs(got.margin - wanted) < 1.5 + 0.1 * std::abs(wanted));
        // Neither the texts read at the same time nor the number of threads changes a bit.
        for (ThreadPool* p : {static_cast<ThreadPool*>(nullptr), &pool}) {
            const auto many = model()->answers()->find(question, {"", "Another text.", text, question + text}, {0, 0, 0, 0}, p);
            REQUIRE(many.size() == 4);
            CHECK(many[0].end == 0);
            CHECK(std::tie(many[2].begin, many[2].end, many[2].margin) == std::tie(got.begin, got.end, got.margin));
        }
    }
    // A title is read, but it is not the answer.
    const std::string title = "Laptops: 14 days. ", text = "They are returned after two weeks at the latest.";
    const auto all = model()->answers()->find("When are laptops returned?", {title + text}, {title.size()})[0];
    CHECK(all.begin >= title.size());
    CHECK(all.margin > 0);
    TempDir t;
    Bytes b = readFile(kRoot / "models/answer.span");
    writeFileAtomic(t.path / "short", std::span(b).first(b.size() - 1));
    CHECK_THROWS_AS(AnswerModel(t.path / "short"), Error);
    CHECK_THROWS_AS(AnswerModel(kRoot / "models/second-look.pair"), Error);
}

TEST_CASE("each token knows the bytes of its word") {
    const std::string text = " Caf\u00e9 AC-2(1), \u6f22\u5b57 supercalifragilistic\n1,250 \u20ac";
    std::vector<WordPiece::Place> places;
    const auto ids = model()->tokenizer().tokenize(text, &places);
    CHECK(ids == model()->tokenizer().tokenize(text));
    REQUIRE(ids.size() == places.size());
    std::vector<std::string> words;
    for (auto& p : places)
        if (const std::string w = text.substr(p.begin, p.end - p.begin); words.empty() || words.back() != w) words.push_back(w);
    CHECK(words == std::vector<std::string>{"Caf\u00e9", "AC", "-", "2", "(", "1", ")", ",", "\u6f22", "\u5b57", "supercalifragilistic", "1", ",", "250", "\u20ac"});
}

TEST_CASE("one dot product gives the average of the encoders' similarities") {
    const char *q = "who can see my salary", *p = "Payroll data is limited to the finance team.";
    double want = 0;
    for (auto& e : model()->encoders()) {
        auto a = e->embedQuery(q), b = e->embed(p);
        want += (simd::dot(a.data(), b.data(), a.size()) - e->cosineFloor()) / (1 - e->cosineFloor()) / 2;
    }
    auto a = model()->embedQuery(q), b = model()->embed(p);
    CHECK(model()->relevance(simd::dot(a.data(), b.data(), a.size())) == doctest::Approx(want).epsilon(1e-4));
}

TEST_CASE("sharing one embedding between threads changes nothing") {
    for (unsigned n : {2u, 3u, 7u, 16u}) {
        ThreadPool pool(n);
        for (const char* s : {"a", "Terminate access when an employee leaves the company"})
            CHECK(model()->embedQuery(s) == model()->embedQuery(s, &pool));
    }
}

TEST_CASE("every CPU code path agrees") {
    const std::string s = "Terminate access when an employee leaves the company";
    const auto best = model()->embed(s);
    for (auto level : {simd::Level::Scalar, simd::Level::Avx2, simd::Level::AvxVnni}) {
        simd::limitTo(level);
        const auto other = model()->embed(s);
        simd::limitTo(simd::Level::Avx512);
        CHECK(simd::dot(best.data(), other.data(), best.size()) > 1.994f);
    }
}

TEST_CASE("matrix products give the same bits on every CPU code path") {
    std::mt19937 rng(8);
    std::normal_distribution<float> normal;
    for (size_t rows : {1u, 2u, 7u, 13u, 65u})
        for (size_t k : {1u, 4u, 30u, 384u, 1537u}) {
            const size_t n = 37;
            std::vector<int8_t> w(k * n);
            for (auto& x : w) x = static_cast<int8_t>(static_cast<int>(rng() % 255) - 127);
            std::vector<float> scale(n), bias(n), x(rows * k);
            for (auto* v : {&scale, &bias, &x})
                for (float& f : *v) f = normal(rng);
            for (size_t i = 0; i < k && rows > 1; ++i) x[i] = i % 2 ? 1.0f : -1.0f;  // the extreme codes throughout
            simd::QuantizedMatrix m;
            m.pack(w.data(), scale.data(), k, n);
            const auto product = [&](simd::Level level) {
                simd::limitTo(level);
                simd::QuantizedRows r;
                r.assign(x.data(), rows, k);
                std::vector<float> out(rows * n);
                simd::matmulColumns(r, m, bias.data(), out.data(), n, 0, 16);
                simd::matmulColumns(r, m, bias.data(), out.data(), n, 16, n);
                simd::limitTo(simd::Level::Avx512);
                return out;
            };
            const auto want = product(simd::Level::Scalar);
            for (auto level : {simd::Level::Avx2, simd::Level::AvxVnni, simd::Level::Avx512}) CHECK(product(level) == want);
            // Close to the exact product: every input is off by at most half a step.
            simd::QuantizedRows r;
            r.assign(x.data(), rows, k);
            for (size_t i = 0; i < rows; ++i)
                for (size_t c = 0; c < n; ++c) {
                    double exact = bias[c], total = 0;
                    for (size_t p = 0; p < k; ++p) {
                        exact += double(x[i * k + p]) * w[p * n + c] * double(scale[c]);
                        total += std::abs(w[p * n + c] * double(scale[c]));
                    }
                    REQUIRE(std::abs(want[i * n + c] - exact) <= 0.51 * double(r.scale[i]) * total + 1e-3 * (1 + std::abs(exact)));
                }
        }
}

TEST_CASE("activation functions agree on every CPU code path") {
    std::mt19937 rng(9);
    std::normal_distribution<float> normal(0, 3);
    for (size_t n : {1u, 8u, 15u, 16u, 200u, 384u}) {
        std::vector<float> x(n), scale(n), shift(n);
        for (auto* v : {&x, &scale, &shift})
            for (float& f : *v) f = normal(rng);
        const auto run = [&](simd::Level level) {
            simd::limitTo(level);
            auto a = x, b = x, c = x;
            simd::gelu(a.data(), n);
            simd::softmax(b.data(), n);
            simd::layerNorm(c.data(), scale.data(), shift.data(), n);
            simd::limitTo(simd::Level::Avx512);
            a.insert(a.end(), b.begin(), b.end());
            if (n > 1) a.insert(a.end(), c.begin(), c.end());
            return a;
        };
        const auto want = run(simd::Level::Scalar);
        for (auto level : {simd::Level::Avx2, simd::Level::Avx512}) {
            const auto got = run(level);
            for (size_t i = 0; i < want.size(); ++i) CHECK(std::abs(got[i] - want[i]) < 2e-5f * (1 + std::abs(want[i])));
        }
    }
}

TEST_CASE("shipped vectors match the model, and only that model") {
    auto cache = VectorCache::load(kRoot / "data/demo.vectors", *model());
    auto docs = loadJsonl(kRoot / "data/internal/internal.jsonl");
    for (size_t i = 0; i < docs.size(); i += 10) {
        auto fresh = embedDocument(docs[i], *model()), cached = embedDocument(docs[i], *model(), &cache);
        CHECK(simd::dot(fresh.vectors.data(), cached.vectors.data(), model()->dim()) > 1.99f);
    }
    CHECK(cache.find("something else") == nullptr);
    TempDir t;
    Bytes b = readFile(kRoot / "data/demo.vectors");
    b[10] ^= 1;
    writeFileAtomic(t.path / "x", b);
    CHECK_THROWS_AS(VectorCache::load(t.path / "x", *model()), Error);
    b[10] ^= 1;
    b.resize(b.size() - 5);
    writeFileAtomic(t.path / "x", b);
    CHECK_THROWS_AS(VectorCache::load(t.path / "x", *model()), Error);
}

TEST_CASE("empty text and damaged model files are handled") {
    CHECK(model()->embed("").size() == 1024);
    TempDir t;
    Bytes b = readFile(kRoot / "models/leaf-ir.vsm");
    writeFileAtomic(t.path / "short", std::span(b).first(b.size() / 2));
    CHECK_THROWS_AS(Embedder(t.path / "short"), Error);
    b[0] ^= 1;
    writeFileAtomic(t.path / "magic", std::span(b).first(1000));
    CHECK_THROWS_AS(Embedder(t.path / "magic"), Error);
}

TEST_CASE("the glossary links everyday wording to official terms") {
    ThreadPool pool(2);
    const auto index = Index::build(corpus(), model()->dim(), model()->digest(), pool);
    const SearchEngine engine(model(), index, pool);
    const AuthorizedView view(*index, demoPolicy().actAs("maya.chen"));
    const auto linked = [&](const char* q) {
        Glossary::Match m;
        (void)engine.questionVector(view, q, &m);
        return m.shown();
    };
    CHECK(linked("our files are locked and they want money").find("ransomware") != std::string::npos);
    CHECK(linked("I want some time off").find("annual leave") != std::string::npos);
    CHECK(linked("zebra crossing paint colours").empty());

    // A linked question moves towards documents about the topic and stays on the same scale.
    const char* q = "website overwhelmed by junk requests until it goes offline";
    const auto doc = model()->embed("SC-5 Denial-of-service Protection. Limit the effects of denial-of-service attacks.");
    const auto to = [&](const std::vector<float>& v) { return model()->relevance(simd::dot(v.data(), doc.data(), doc.size())); };
    const auto plain = model()->embedQuery(q), with = engine.questionVector(view, q);
    CHECK(to(with) > to(plain) + 0.05);
    CHECK(to(with) <= 1);

    // An answer that fits better than any glossary phrase leaves the question as it is.
    auto m = model()->glossary()->closest(plain, *model());
    auto same = plain;
    Glossary::link(same, m, m.similarity);
    CHECK(m.weight == 0);
    CHECK(same == plain);
}

TEST_CASE("glossary files are checked, and missing vectors are computed") {
    TempDir t;
    const auto write = [&](std::string_view s) {
        writeFileAtomic(t.path / kGlossaryFile, {reinterpret_cast<const uint8_t*>(s.data()), s.size()});
    };
    write("# comment\r\n\r\nzebra husbandry | stripy horse care ; looking after zebras\r\n");
    const Glossary g(t.path / kGlossaryFile, *model());
    REQUIRE(g.size() == 1);
    const auto m = g.closest(model()->embedQuery("looking after zebras"), *model());
    REQUIRE(m.terms);
    CHECK(*m.terms == "zebra husbandry");
    CHECK(m.similarity == doctest::Approx(1));

    Glossary::pack(t.path / kGlossaryFile, *model());
    const Glossary packed(t.path / kGlossaryFile, *model());
    const auto a = model()->embedQuery("care for a stripy horse");
    CHECK(g.closest(a, *model()).similarity == doctest::Approx(packed.closest(a, *model()).similarity).epsilon(1e-3));
    for (const char* bad : {"no bar here", "| phrase", "terms |", "terms | ; ;", "x | \xff"}) {
        write(bad);
        CHECK_THROWS_AS(Glossary(t.path / kGlossaryFile, *model()), Error);
    }
}
TEST_CASE("a document's vectors are those of its title with each whole passage") {
    Document d{"x", "Leave", "", "", {}};
    for (int i = 0; i < 60; ++i) d.text += "Rule " + std::to_string(i) + " says how many days off a new employee gets. ";
    d.summary = "How much holiday you get.";
    ThreadPool pool(3);
    const EmbeddedDocument alone = embedDocument(d, *model()), shared = embedDocument(d, *model(), nullptr, &pool);
    REQUIRE(alone.passages.size() > 3);
    CHECK(alone.vectors == shared.vectors);
    for (size_t p = 0; p < alone.passages.size(); ++p) {
        const Passage& r = alone.passages[p];
        const auto want = model()->embed("Leave. " + (r.end ? d.text.substr(r.begin, r.end - r.begin) : d.summary));
        CHECK(std::equal(want.begin(), want.end(), alone.vectors.begin() + static_cast<ptrdiff_t>(p * model()->dim())));
    }
}

TEST_SUITE_END();
