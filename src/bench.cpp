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
    std::shared_ptr<const Index> build(size_t n, ThreadPool& pool) {
        std::vector<EmbeddedDocument> docs(n);
        for (size_t i = 0; i < n; ++i) {
            auto& e = docs[i];
            e.doc.id = "doc-" + std::to_string(i);
            e.doc.title = word() + " " + word();
            for (int w = 0; w < 80; ++w) e.doc.text += word() + " ";
            // Eight access rules; the benchmark user can read half of them.
            e.doc.acl = {Level::Internal, {"team" + std::to_string(i % 8)}, {}};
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

AccessContext reader(size_t teams) {
    Policy p(KdfParams{8, 1});
    std::vector<std::string> roles;
    for (size_t i = 0; i < 8; ++i) {
        p.addRole("team" + std::to_string(i));
        if (i < teams) roles.push_back("team" + std::to_string(i));
    }
    p.addUser("bench", "", "benchmark user only", Level::Internal, roles);
    return p.actAs("bench");
}

}  // namespace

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
