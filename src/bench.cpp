// Latency, throughput and thread scaling on synthetic corpora.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>

#include "app.hpp"
#include "json.hpp"

namespace vs {
namespace {

using Clock = std::chrono::steady_clock;
double ms(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }

struct Corpus {
    std::mt19937_64 rng{42};
    std::vector<double> cdf;  // Zipf word frequencies
    static constexpr size_t kWords = 20000, kDim = 1024;

    Corpus() {
        double s = 0;
        for (size_t i = 0; i < kWords; ++i) cdf.push_back(s += 1.0 / std::pow(static_cast<double>(i) + 2.7, 1.07));
        for (double& c : cdf) c /= s;
    }
    std::string word() {
        double u = std::uniform_real_distribution<>()(rng);
        auto i = std::lower_bound(cdf.begin(), cdf.end(), u) - cdf.begin();
        return "w" + std::to_string(i) + "x";
    }
    // Related texts have similar vectors, so these come in 500 clusters around a shared direction.
    std::vector<std::vector<float>> topics;
    std::vector<float> vector() {
        std::normal_distribution<float> n;
        if (topics.empty()) {
            std::vector<float> shared(kDim);
            for (float& f : shared) f = n(rng);
            for (int t = 0; t < 500; ++t) {
                topics.push_back(shared);
                for (float& f : topics.back()) f += n(rng);
            }
        }
        std::vector<float> v = topics[rng() % topics.size()];
        for (float& f : v) f += n(rng);
        float len = std::sqrt(simd::dot(v.data(), v.data(), kDim));
        for (float& f : v) f /= len;
        return v;
    }
    std::shared_ptr<const Index> build(size_t n, ThreadPool& pool, size_t rules = 8) {
        std::vector<EmbeddedDocument> docs(n);
        for (size_t i = 0; i < n; ++i) {
            auto& e = docs[i];
            e.doc.id = "doc-" + std::to_string(i);
            e.doc.title = word() + " " + word();
            for (int w = 0; w < 80; ++w) e.doc.text += word() + " ";
            // The benchmark user can read half of the access rules.
            e.doc.acl = {Level::Internal, {"team" + std::to_string(i % rules)}, {}};
            e.passages = {{0, static_cast<uint32_t>(e.doc.text.size())}};
            e.vectors = vector();
        }
        return Index::build(std::move(docs), kDim, Digest{}, pool);
    }
};

struct Latency {
    double p50, p95, p99;
};
Latency percentiles(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    auto at = [&](double q) { return v[static_cast<size_t>(q * static_cast<double>(v.size() - 1))]; };
    return {at(0.50), at(0.95), at(0.99)};
}

AccessContext reader(size_t teams, size_t rules = 8) {
    Policy p(KdfParams{8, 1});
    std::vector<std::string> roles;
    for (size_t i = 0; i < rules; ++i) {
        p.addRole("team" + std::to_string(i));
        if (i < teams) roles.push_back("team" + std::to_string(i));
    }
    p.addUser("bench", "", "benchmark user only", Level::Internal, roles);
    return p.actAs("bench");
}

}  // namespace

// Can someone tell from the time an answer takes that hidden documents contain a word? Measured inside the program, where the
// times are much cleaner than any that arrive over a network.
int runTimingBench(const std::filesystem::path& jsonOut) {
    constexpr size_t kDocs = 100000, kVisible = 20, kWordsEach = 12, kRounds = 400;
    const std::vector<size_t> hiddenIn{0, 10, 100, 1000, 10000, 50000};
    ThreadPool builders(std::max(1u, std::thread::hardware_concurrency())), pool(1);
    // Names are equally long, and every line has each of the six places among the words of a text equally often. Without that,
    // the words themselves made a difference of half a microsecond.
    const auto name = [](size_t place, size_t w) { return "probe" + std::to_string(place) + static_cast<char>('a' + w) + "x"; };
    const auto lineAt = [&](size_t place, size_t w) { return (place + w) % hiddenIn.size(); };
    std::printf("%zu documents, half of them hidden. Each word is in %zu documents that the person may read, and in more that are hidden.\n"
                "%zu searches for each line, in random order, one thread. 50%% is guessing.\n\n", kDocs, kVisible, kWordsEach * kRounds);
    std::printf("  %-22s  %22s  %22s\n", "", "one index, filtered", "VaultSearch");
    std::printf("  %-22s  %9s  %11s  %9s  %11s\n", "hidden documents with", "median", "told from 0", "median", "told from 0");
    std::vector<std::vector<Latency>> latency(2);
    std::vector<std::vector<double>> told(2);
    for (const bool split : {false, true}) {
        Corpus corpus;  // the same texts for both
        std::vector<EmbeddedDocument> docs(kDocs);
        // The documents with an even number are visible. Words with the same number w are in the same ones, so that the lines
        // differ only in what is hidden.
        for (size_t i = 0; i < kDocs; ++i) {
            auto& e = docs[i];
            e.doc.id = "doc-" + std::to_string(i);
            for (int w = 0; w < 40; ++w) e.doc.text += corpus.word() + " ";
            for (size_t place = 0; place < hiddenIn.size(); ++place)
                for (size_t w = 0; w < kWordsEach; ++w) {
                    const size_t k = hiddenIn[lineAt(place, w)];
                    if (i % 2 == 0 ? (i / 2 + w * 131) % (kDocs / 2 / kVisible) == 0 : k > 0 && (i / 2 + w) % (kDocs / 2 / k) == 0)
                        e.doc.text += name(place, w) + " ";
                }
            e.doc.acl = {Level::Internal, {split && i % 2 ? "team1" : "team0"}, {}};
            e.passages = {{0, static_cast<uint32_t>(e.doc.text.size())}};
            e.vectors.assign(16, 0.25f);
        }
        const SearchEngine engine(nullptr, Index::build(std::move(docs), 16, Digest{}, builders), pool);
        const AccessContext who = reader(1, 2);
        SearchOptions opt;
        opt.mode = Mode::Keyword;
        opt.limit = 10;  // always full, so that both designs differ only in what is scored
        std::vector<std::pair<size_t, size_t>> order;
        for (size_t place = 0; place < hiddenIn.size(); ++place)
            for (size_t w = 0; w < kWordsEach; ++w) order.emplace_back(place, w);
        std::vector<std::vector<double>> times(hiddenIn.size());
        for (size_t round = 0; round < kRounds + 20; ++round) {  // the first ones warm up
            std::shuffle(order.begin(), order.end(), corpus.rng);
            for (auto [place, w] : order) {
                const std::string word = name(place, w);
                const auto a = Clock::now();
                const AuthorizedView view(engine.index(), who);
                (void)engine.search(view, word, {}, opt);
                if (round >= 20) times[lineAt(place, w)].push_back(ms(a, Clock::now()) * 1000);
            }
        }
        for (auto& t : times) {
            // How often a search for this word took longer than one for a word that no hidden document has.
            std::vector<double> none = times[0];
            std::sort(none.begin(), none.end());
            double longer = 0;
            for (double x : t) {
                const auto [lo, hi] = std::equal_range(none.begin(), none.end(), x);
                longer += (static_cast<double>(lo - none.begin()) + static_cast<double>(hi - none.begin())) / 2;
            }
            told[split].push_back(longer / static_cast<double>(t.size() * none.size()));
            latency[split].push_back(percentiles(t));
        }
    }
    nlohmann::ordered_json report = {{"documents", kDocs}, {"searches", kWordsEach * kRounds}, {"simd", simd::backend()}};
    for (size_t k = 0; k < hiddenIn.size(); ++k) {
        std::printf("  %-22zu  %6.1f us  %10.1f%%  %6.1f us  %10.1f%%\n", hiddenIn[k], latency[0][k].p50, 100 * told[0][k], latency[1][k].p50, 100 * told[1][k]);
        report["words"].push_back({{"hidden_documents", hiddenIn[k]}, {"filtered_us", latency[0][k].p50}, {"filtered_told", told[0][k]},
                                   {"vaultsearch_us", latency[1][k].p50}, {"vaultsearch_told", told[1][k]}});
    }
    if (!jsonOut.empty()) std::ofstream(jsonOut) << report.dump(2) << "\n";
    return 0;
}

int runRulesBench(size_t documents, const std::filesystem::path& jsonOut) {
    const unsigned threads = std::min(4u, std::max(1u, std::thread::hardware_concurrency()));
    ThreadPool builders(std::max(1u, std::thread::hardware_concurrency())), pool(threads);
    std::printf("%zu documents, evenly spread over the access rules. One person may read half of the rules, another ten of them.\n"
                "Milliseconds per search, median and 99th percentile, %u threads, %s\n"
                "1 rule: the usual shared index, which ranks all documents and filters afterwards\n\n", documents, threads, simd::backend());
    std::printf("  %7s  %8s  %8s  %17s  %17s  %17s\n", "rules", "build s", "words MB", "half: keywords", "half: both", "ten rules: both");
    nlohmann::ordered_json report = {{"documents", documents}, {"threads", threads}, {"simd", simd::backend()}};
    for (size_t rules : {size_t{1}, size_t{2}, size_t{10}, size_t{100}, size_t{1000}, size_t{10000}, size_t{100000}}) {
        if (rules > documents) break;
        Corpus corpus;  // the same texts, vectors and questions every time
        const auto start = Clock::now();
        const auto index = corpus.build(documents, builders, rules);
        const double seconds = ms(start, Clock::now()) / 1000;
        SearchEngine engine(nullptr, index, pool);
        std::vector<std::pair<std::string, std::vector<float>>> queries;
        for (int i = 0; i < 200; ++i)
            queries.emplace_back(corpus.word() + " " + corpus.word() + " " + corpus.word() + " " + corpus.word(), corpus.vector());
        const auto time = [&](const AccessContext& who, Mode mode) {
            SearchOptions opt;
            if (rules == 1) opt.limit = 100;  // the usual design ranks everything, then filters the best hundred
            opt.mode = mode;
            std::vector<double> v;
            for (int round = 0; round < 2; ++round) {  // the first one warms up
                v.clear();
                for (auto& [text, vec] : queries) {
                    const auto a = Clock::now();
                    const AuthorizedView view(*index, who);  // decided anew for each question, as in the server
                    (void)engine.search(view, text, vec, opt);
                    v.push_back(ms(a, Clock::now()));
                }
            }
            return percentiles(v);
        };
        const AccessContext half = reader(std::max<size_t>(1, rules / 2), rules), few = reader(std::clamp<size_t>(rules / 2, 1, 10), rules);
        const Latency words = time(half, Mode::Keyword), both = time(half, Mode::Hybrid), ten = time(few, Mode::Hybrid);
        const double megabytes = static_cast<double>(index->keywordBytes()) / 1e6;
        std::printf("  %7zu  %8.1f  %8.0f  %8.2f %8.2f  %8.2f %8.2f  %8.2f %8.2f\n", rules, seconds, megabytes, words.p50, words.p99, both.p50,
                    both.p99, ten.p50, ten.p99);
        std::fflush(stdout);
        report["rules"].push_back({{"rules", rules}, {"build_s", seconds}, {"keyword_index_mb", megabytes},
                                   {"half_keywords_ms", {words.p50, words.p99}}, {"half_both_ms", {both.p50, both.p99}},
                                   {"ten_rules_both_ms", {ten.p50, ten.p99}}});
    }
    if (!jsonOut.empty()) std::ofstream(jsonOut) << report.dump(2) << "\n";
    return 0;
}

int runBench(const std::shared_ptr<const Embedder>& model, size_t maxDocs, const std::filesystem::path& jsonOut) {
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    std::vector<unsigned> threadCounts;
    for (unsigned t = 1; t < cores; t *= 2) threadCounts.push_back(t);
    threadCounts.push_back(cores);
    nlohmann::ordered_json report;
    report["cores"] = cores;
    report["simd"] = simd::backend();
    std::printf("CPU: %u hardware threads, %s\n\n", cores, simd::backend());

    if (model) {
        const std::string q = "how do we stop former employees from getting into our systems";
        std::string passage;
        while (model->tokenizer().tokenize(passage).size() < 160) passage += "Organizations review and update access agreements. ";
        auto time = [&](const std::string& s, int n) {
            (void)model->embed(s);
            std::vector<double> v;
            for (int i = 0; i < n; ++i) {
                auto a = Clock::now();
                (void)model->embed(s);
                v.push_back(ms(a, Clock::now()));
            }
            return percentiles(v).p50;
        };
        double question = time(q, 200), full = time(passage, 30);
        report["embed_question_ms"] = question;
        report["embed_passage_ms"] = full;
        std::printf("Embedding, one thread: question %.1f ms, 160-token passage %.1f ms\n\n", question, full);
    }

    std::printf("Hybrid search, one query at a time (the user may read half of the documents)\n");
    std::printf("  %9s  %7s  %9s  %9s  %9s  %8s\n", "documents", "threads", "p50 ms", "p95 ms", "p99 ms", "speedup");
    Corpus corpus;
    AccessContext who = reader(4);
    std::shared_ptr<const Index> largest;
    for (size_t n : {size_t{10000}, size_t{50000}, size_t{200000}, size_t{500000}}) {
        if (n > maxDocs) break;
        {
            ThreadPool builders(cores);
            largest = corpus.build(n, builders);
        }
        AuthorizedView view(*largest, who);
        std::vector<std::pair<std::string, std::vector<float>>> queries;
        for (int i = 0; i < 200; ++i)
            queries.emplace_back(corpus.word() + " " + corpus.word() + " " + corpus.word() + " " + corpus.word(), corpus.vector());
        double base = 0;
        for (unsigned t : threadCounts) {
            ThreadPool pool(t);
            SearchEngine engine(nullptr, largest, pool);
            for (int i = 0; i < 10; ++i) (void)engine.search(view, queries[0].first, queries[0].second, {});
            std::vector<double> v;
            for (auto& [text, vec] : queries) {
                auto a = Clock::now();
                (void)engine.search(view, text, vec, {});
                v.push_back(ms(a, Clock::now()));
            }
            Latency l = percentiles(v);
            if (t == 1) base = l.p50;
            std::printf("  %9zu  %7u  %9.2f  %9.2f  %9.2f  %7.2fx\n", n, t, l.p50, l.p95, l.p99, base / l.p50);
            report["latency"].push_back({{"documents", n}, {"threads", t}, {"p50_ms", l.p50}, {"p95_ms", l.p95}, {"p99_ms", l.p99}});
        }
    }
    if (!largest) throw Error("--max-docs must be at least 10000");

    std::printf("\nThroughput with simultaneous users, %zu documents\n", largest->docCount());
    std::printf("  %7s  %12s  %8s\n", "users", "queries/s", "speedup");
    double base = 0;
    for (unsigned t : threadCounts) {
        ThreadPool inlinePool(1);  // each user's query runs on that user's thread
        SearchEngine engine(nullptr, largest, inlinePool);
        AuthorizedView view(*largest, who);
        std::vector<std::pair<std::string, std::vector<float>>> queries;
        for (int i = 0; i < 64; ++i) queries.emplace_back(corpus.word() + " " + corpus.word() + " " + corpus.word(), corpus.vector());
        std::atomic<size_t> done{0};
        auto start = Clock::now(), stop = start + std::chrono::seconds(2);
        std::vector<std::thread> users;
        for (unsigned u = 0; u < t; ++u)
            users.emplace_back([&, u] {
                for (size_t i = u; Clock::now() < stop; ++i, ++done)
                    (void)engine.search(view, queries[i % 64].first, queries[i % 64].second, {});
            });
        for (auto& u : users) u.join();
        double qps = static_cast<double>(done) / (ms(start, Clock::now()) / 1000);
        if (t == 1) base = qps;
        std::printf("  %7u  %12.1f  %7.2fx\n", t, qps, qps / base);
        report["throughput"].push_back({{"users", t}, {"queries_per_second", qps}});
    }

    std::printf("\nCost follows what a user may read, %zu documents, %u threads\n", largest->docCount(), cores);
    ThreadPool pool(cores);
    SearchEngine engine(nullptr, largest, pool);
    for (size_t teams : {size_t{1}, size_t{4}, size_t{8}}) {
        AccessContext c = reader(teams);
        AuthorizedView view(*largest, c);
        std::vector<double> v;
        for (int i = 0; i < 100; ++i) {
            auto vec = corpus.vector();
            auto text = corpus.word() + " " + corpus.word();
            auto a = Clock::now();
            (void)engine.search(view, text, vec, {});
            v.push_back(ms(a, Clock::now()));
        }
        std::printf("  may read %6zu documents: p50 %.2f ms\n", view.docCount(), percentiles(v).p50);
        report["by_visibility"].push_back({{"readable", view.docCount()}, {"p50_ms", percentiles(v).p50}});
    }
    if (!jsonOut.empty()) {
        std::ofstream(jsonOut) << report.dump(2) << "\n";
        std::printf("\nWrote %s\n", jsonOut.string().c_str());
    }
    return 0;
}

}  // namespace vs
