#include "helpers.hpp"

TEST_SUITE_BEGIN("concurrency");

TEST_CASE("parallelFor runs every item once, also when nested") {
    ThreadPool pool(4);
    std::vector<std::atomic<int>> n(1000);
    pool.parallelFor(10, [&](size_t i) { pool.parallelFor(100, [&](size_t j) { ++n[i * 100 + j]; }); });
    for (auto& x : n) REQUIRE(x == 1);
}

TEST_CASE("exceptions reach the caller and the pool stays usable") {
    ThreadPool pool(4);
    for (int i = 0; i < 200; ++i)
        CHECK_THROWS_AS(pool.parallelFor(50, [](size_t k) { if (k == 17) throw Error("x"); }), Error);
    std::atomic<int> n{0};
    pool.parallelFor(100, [&](size_t) { ++n; });
    CHECK(n == 100);
}

TEST_CASE("thread count never changes results") {
    ThreadPool one(1), many(8);
    auto a = Index::build(corpus(), model()->dim(), model()->digest(), one), b = Index::build(corpus(), model()->dim(), model()->digest(), many);
    CHECK(a->serialize() == b->serialize());
    Policy p = demoPolicy();
    for (const char* q : {"password rules", "who approves purchases", "AC-1"})
        checkSameHits(SearchEngine(model(), a, one).search(p.actAs("maya.chen"), q),
                      SearchEngine(model(), b, many).search(p.actAs("maya.chen"), q));
}

TEST_CASE("simultaneous users get their own results") {
    ThreadPool pool(4);
    SearchEngine engine(model(), Index::build(corpus(), model()->dim(), model()->digest(), pool), pool);
    Policy p = demoPolicy();
    const std::string q = "confidential plans for the company";
    std::vector<std::vector<Hit>> expected;
    for (auto& u : demoUsers()) expected.push_back(engine.search(p.actAs(u.name), q));
    std::atomic<int> wrong{0};
    std::vector<std::thread> th;
    for (size_t i = 0; i < demoUsers().size(); ++i)
        th.emplace_back([&, i] {
            AccessContext who = p.actAs(demoUsers()[i].name);
            for (int k = 0; k < 12; ++k) {
                auto h = engine.search(who, q);
                bool same = h.size() == expected[i].size();
                for (size_t x = 0; same && x < h.size(); ++x) same = h[x].id == expected[i][x].id && h[x].score == expected[i][x].score;
                if (!same) ++wrong;
            }
        });
    for (auto& t : th) t.join();
    CHECK(wrong == 0);
}
TEST_SUITE_END();
