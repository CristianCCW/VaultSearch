// Search quality on public benchmarks in the BEIR layout, judged by people unconnected to this
// project. tools/fetch_beir.py downloads them; nothing in the program was tuned on them.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <random>
#include <sstream>

#include "app.hpp"
#include "json.hpp"

namespace fs = std::filesystem;
using nlohmann::json;

namespace vs {
namespace {

struct Question {
    std::string id, text;
    std::map<std::string, int> grades;  // judged documents; 0 or absent = not relevant
};

template <class F>
void eachLine(const std::string& data, const F& f) {
    std::istringstream in(data);
    for (std::string line; std::getline(in, line);)
        if (!line.empty()) f(line);
}

std::vector<Question> loadQuestions(const fs::path& dir) {
    std::map<std::string, Question> byId;
    bool first = true;
    eachLine(readTextFile(dir / "test.tsv"), [&](const std::string& line) {
        if (std::exchange(first, false)) return;  // column names
        std::istringstream in(line);
        std::string q, d;
        int grade = 0;
        if (!(in >> q >> d >> grade)) throw Error("cannot read a line of test.tsv: " + line);
        if (grade > 0) byId[q].grades[d] = grade;
    });
    eachLine(readTextFile(dir / "queries.jsonl"), [&](const std::string& line) {
        const json j = json::parse(line);
        auto it = byId.find(j.at("_id").get<std::string>());
        if (it == byId.end()) return;
        it->second.id = it->first;
        it->second.text = j.at("text").get<std::string>();
    });
    std::vector<Question> out;
    for (auto& [id, q] : byId) {
        if (q.id.empty()) throw Error("queries.jsonl lacks question " + id);
        out.push_back(std::move(q));
    }
    return out;
}

struct Measures {
    double ndcg = 0, recall = 0, first = 0;
};

// The definitions of trec_eval: nDCG with the grade as gain, over the first 10 results; recall
// over the first 100.
Measures measure(const std::vector<Hit>& hits, const std::map<std::string, int>& grades) {
    Measures m;
    double dcg = 0, ideal = 0, found = 0;
    for (size_t i = 0; i < hits.size() && i < 100; ++i) {
        const auto it = grades.find(hits[i].id);
        if (it == grades.end()) continue;
        ++found;
        if (i < 10) dcg += it->second / std::log2(static_cast<double>(i) + 2);
        if (i == 0) m.first = 1;
    }
    std::vector<int> best;
    for (auto& [id, g] : grades) best.push_back(g);
    std::sort(best.rbegin(), best.rend());
    for (size_t i = 0; i < best.size() && i < 10; ++i) ideal += best[i] / std::log2(static_cast<double>(i) + 2);
    m.ndcg = dcg / ideal;
    m.recall = found / static_cast<double>(grades.size());
    return m;
}

double mean(const std::vector<double>& v) {
    double s = 0;
    for (double x : v) s += x;
    return s / static_cast<double>(v.size());
}

// 95% bootstrap interval of a mean: how much it would vary with other questions of this kind.
std::pair<double, double> interval(const std::vector<double>& v) {
    std::mt19937_64 rng(1);
    std::vector<double> means;
    for (int i = 0; i < 10000; ++i) {
        double s = 0;
        for (size_t k = 0; k < v.size(); ++k) s += v[rng() % v.size()];
        means.push_back(s / static_cast<double>(v.size()));
    }
    std::sort(means.begin(), means.end());
    return {means[250], means[9749]};
}

}  // namespace

int runBeir(const std::shared_ptr<const Embedder>& model, ThreadPool& pool, const fs::path& dir, const fs::path& runs,
            double atLeast, const Progress& progress) {
    const std::vector<Question> questions = loadQuestions(dir);
    std::vector<Document> docs;
    eachLine(readTextFile(dir / "corpus.jsonl"), [&](const std::string& line) {
        const json j = json::parse(line);
        Document d;
        d.id = j.at("_id").get<std::string>();
        d.title = j.value("title", "");
        d.text = j.at("text").get<std::string>();
        d.acl = {Level::Public, {"*"}, {}};
        docs.push_back(std::move(d));
    });
    const size_t count = docs.size();
    const SearchEngine engine(model, Index::build(embedAll(std::move(docs), *model, pool, progress), model->dim(), model->digest(), pool),
                              pool);
    Policy policy(KdfParams{8, 1});
    policy.addRole("reader");
    policy.addUser("reader", "", "evaluation only", Level::Public, {"reader"});
    const AuthorizedView view(engine.index(), policy.actAs("reader"));

    struct Setup {
        const char *name, *file;
        Mode mode;
        bool glossary, secondLook;
    };
    const Setup setups[] = {{"keywords only (BM25)", "keyword", Mode::Keyword, false, false},
                            {"meaning only", "semantic", Mode::Semantic, false, false},
                            {"both", "fusion", Mode::Hybrid, false, false},
                            {"both, second look", "second-look", Mode::Hybrid, false, true},
                            {"as shipped (with glossary)", "hybrid", Mode::Hybrid, true, true}};
    std::printf("%s: %zu documents, %zu questions with relevance judgements\n", dir.filename().string().c_str(), count,
                questions.size());
    std::printf("  %-28s nDCG@10  Recall@100  Top hit\n", "");
    std::vector<double> baseline, last;
    for (const Setup& s : setups) {
        std::vector<double> ndcg, recall, first;
        std::ofstream run;
        if (!runs.empty()) {
            fs::create_directories(runs);
            run.open(runs / (dir.filename().string() + "." + s.file + ".run"));
            run.precision(12);
        }
        for (const Question& q : questions) {
            std::vector<float> vec;
            if (s.mode != Mode::Keyword)
                vec = s.glossary ? engine.questionVector(view, q.text) : model->embedQuery(q.text, &pool);
            SearchOptions o;
            o.mode = s.mode;
            o.limit = 100;
            o.secondLook = s.secondLook;
            const auto hits = engine.search(view, q.text, vec, o);
            const Measures m = measure(hits, q.grades);
            ndcg.push_back(m.ndcg);
            recall.push_back(m.recall);
            first.push_back(m.first);
            for (size_t i = 0; run && !runs.empty() && i < hits.size(); ++i)
                run << q.id << " Q0 " << hits[i].id << ' ' << i + 1 << ' ' << hits[i].score << " vaultsearch\n";
        }
        std::printf("  %-28s %7.3f  %10.3f  %7.3f\n", s.name, mean(ndcg), mean(recall), mean(first));
        std::fflush(stdout);
        if (baseline.empty()) baseline = ndcg;
        last = std::move(ndcg);
    }
    std::vector<double> gain;
    for (size_t i = 0; i < last.size(); ++i) gain.push_back(last[i] - baseline[i]);
    const auto [low, high] = interval(gain);
    std::printf("  As shipped, compared with keywords only: %+.3f nDCG@10 (95%% interval %+.3f to %+.3f)\n", mean(gain), low, high);
    if (mean(last) < atLeast) {
        std::printf("  Below the required %.3f\n", atLeast);
        return 1;
    }
    return 0;
}

}  // namespace vs
