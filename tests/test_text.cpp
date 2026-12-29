#include <chrono>

#include "helpers.hpp"
#include "text.hpp"

TEST_SUITE_BEGIN("text");

static std::vector<std::string> terms(std::string_view s) {
    std::vector<std::string> v;
    for (auto& t : analyze(s)) v.push_back(t.text);
    return v;
}
using V = std::vector<std::string>;

TEST_CASE("Porter stemmer matches published examples") {
    for (auto [in, out] : std::initializer_list<std::pair<const char*, const char*>>{
             {"caresses", "caress"}, {"ponies", "poni"}, {"cats", "cat"}, {"agreed", "agre"}, {"plastered", "plaster"},
             {"motoring", "motor"}, {"sing", "sing"}, {"conflated", "conflat"}, {"hopping", "hop"}, {"falling", "fall"},
             {"filing", "file"}, {"happy", "happi"}, {"sky", "sky"}, {"relational", "relat"}, {"digitizer", "digit"},
             {"operator", "oper"}, {"hopefulness", "hope"}, {"electrical", "electr"}, {"adjustment", "adjust"},
             {"adoption", "adopt"}, {"probate", "probat"}, {"rate", "rate"}, {"controlling", "control"}, {"roll", "roll"},
             {"is", "is"}})
        CHECK_MESSAGE(porterStem(in) == out, in);
}

TEST_CASE("identifiers stay whole and ignore zero padding") {
    CHECK(terms("AC-2(1)") == V{"ac-2(1)", "ac"});
    CHECK(terms("AC-02") == terms("ac-2"));
    CHECK(terms("PR.DS-01")[0] == "pr.ds-1");
    CHECK(terms("see 03.05.03.")[1] == "3.5.3");
    CHECK(terms("INC-2026-014") == V{"inc-2026-14", "inc", "2026", "014"});
    CHECK(terms("AC-2 (1)")[0] == "ac-2");
}

TEST_CASE("Word's own hyphens join identifiers too") {
    for (const char* text : {"AC-2", "AC\u20112", "AC\u20102"}) CHECK(analyze(text)[0].text == analyze("AC-2")[0].text);
    CHECK(analyze("AC\u20112")[0].identifier);
}

TEST_CASE("ordinary words are folded, stemmed and filtered") {
    CHECK(terms("The accounts are Disabled") == V{"account", "disabl"});
    CHECK(terms("Café ZÜRICH") == V{"cafe", "zurich"});
    CHECK(terms("Cafe\u0301s") == terms("cafés"));
    CHECK(terms("multi-factor") == V{"multi", "factor", porterStem("multifactor")});
    CHECK(terms("").empty());
    CHECK(terms("!!! --- ()").empty());
}

TEST_CASE("term ranges point back into the source") {
    std::string s = "Über die AC-2(1) Regel";
    for (auto& t : analyze(s)) REQUIRE(t.end <= s.size());
    auto t = analyze(s);
    CHECK(s.substr(t[0].begin, t[0].end - t[0].begin) == "Über");
    CHECK(s.substr(t[2].begin, t[2].end - t[2].begin) == "AC-2(1)");
}

TEST_CASE("hostile bytes never crash or hang the analyzers") {
    std::mt19937 rng(7);
    const std::string alphabet = std::string("aA1.-_/() \n\t") + '\0' + "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xFF\xC0\xED\xA0\x80";
    for (int i = 0; i < 3000; ++i) {
        std::string s;
        for (size_t n = rng() % 60; n; --n) s += alphabet[rng() % alphabet.size()];
        for (auto& t : analyze(s)) REQUIRE((t.begin < t.end && t.end <= s.size()));
        (void)model()->tokenizer().tokenize(s);
        for (auto& p : splitPassages(s, model()->tokenizer(), 12)) REQUIRE((p.begin <= p.end && p.end <= s.size()));
    }
    CHECK_FALSE(uni::isValidUtf8("\xC0\xAF"));      // overlong
    CHECK_FALSE(uni::isValidUtf8("\xED\xA0\x80"));  // surrogate
    CHECK(uni::isValidUtf8("\xEF\xBF\xBD ok é"));
}

TEST_CASE("endless words are cut into passages quickly") {
    std::string text;
    for (int i = 0; i < 200; ++i) text += "a ";
    text += std::string(300'000, 'a');  // took quadratic time once: over ten seconds
    const auto start = std::chrono::steady_clock::now();
    for (auto& p : splitPassages(text, model()->tokenizer(), 160)) CHECK(p.end - p.begin < 5000);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(8));
}

TEST_CASE("passages cover the text and respect the token budget") {
    std::string text;
    for (int i = 0; i < 200; ++i) text += "Sentence number " + std::to_string(i) + " describes a control. ";
    text += std::string(5000, 'z') + " end";
    auto ps = splitPassages(text, model()->tokenizer(), 100);
    CHECK(ps.size() > 5);
    CHECK(ps.front().begin == 0);
    CHECK(ps.back().end == text.size());
    for (size_t i = 0; i < ps.size(); ++i) {
        CHECK(model()->tokenizer().tokenize(text.substr(ps[i].begin, ps[i].end - ps[i].begin)).size() <= 110);
        if (i) {
            for (size_t k = ps[i - 1].end; k < ps[i].begin; ++k) REQUIRE(text[k] == ' ');
            REQUIRE(ps[i].end > ps[i - 1].end);
        }
    }
}
TEST_SUITE_END();
