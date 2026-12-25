// Search-quality measurement against data/eval/queries.json.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

#include "app.hpp"
#include "json.hpp"

namespace vs {
namespace {

struct Query {
    std::string text, type, split;
    std::set<std::string> relevant;
    std::vector<float> vec;
};
struct Metrics {
    double ndcg = 0, mrr = 0, recall = 0, top1 = 0;
    size_t n = 0;
    void add(const Metrics& o) {
        ndcg += o.ndcg;
        mrr += o.mrr;
        recall += o.recall;
        top1 += o.top1;
        ++n;
    }
};

Metrics score(const std::vector<Hit>& hits, const std::set<std::string>& rel) {
    Metrics m;
    double dcg = 0, ideal = 0, found = 0;
    for (size_t i = 0; i < hits.size() && i < 10; ++i) {
        if (!rel.contains(hits[i].id)) continue;
        dcg += 1 / std::log2(static_cast<double>(i) + 2);
        found += 1;
        if (m.mrr == 0) m.mrr = 1 / static_cast<double>(i + 1);
        if (i == 0) m.top1 = 1;
    }
    size_t best = std::min<size_t>(rel.size(), 10);
    for (size_t i = 0; i < best; ++i) ideal += 1 / std::log2(static_cast<double>(i) + 2);
    m.ndcg = dcg / ideal;
    m.recall = found / static_cast<double>(best);
    return m;
}

}  // namespace

int runEval(Vault& vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const std::filesystem::path& file,
            bool sweep) {
    std::vector<Query> queries;
    for (auto& j : nlohmann::json::parse(readTextFile(file))) {
        Query q{j.at("query"), j.at("type"), j.at("split"), {}, {}};
        for (auto& r : j.at("relevant")) q.relevant.insert(r.get<std::string>());
        queries.push_back(std::move(q));
    }
    SearchEngine engine(model, vault.loadIndex(pool), pool);
    for (auto& q : queries)
        for (auto& id : q.relevant)
            if (!engine.index().containsId(id)) throw Error("the vault lacks labelled document " + id + "; use the demo vault");

    // Quality is measured with an identity that may read everything.
    Policy all(KdfParams{8, 1});
    std::vector<std::string> roles = {"employee", "contractor", "engineering", "hr", "hr-lead", "finance",
                                      "legal",    "security",   "security-lead", "executive"};
    for (auto& r : roles) all.addRole(r);
    all.addUser("evaluator", "", "evaluation only", Level::Secret, roles);
    // Documents that deny contractors must stay visible too.
    roles.erase(roles.begin() + 1);
    all.setAccess("evaluator", {}, roles);
    AccessContext who = all.actAs("evaluator");
    AuthorizedView view(engine.index(), who);

    for (auto& q : queries) q.vec = engine.questionVector(view, q.text);

    auto run = [&](const SearchOptions& opt, const std::string& split, const std::string& type) {
        Metrics sum;
        for (auto& q : queries)
            if ((split.empty() || q.split == split) && (type.empty() || q.type == type))
                sum.add(score(engine.search(view, q.text, q.vec, opt), q.relevant));
        return sum;
    };
    auto print = [](const std::string& name, const Metrics& m) {
        auto n = static_cast<double>(m.n);
        std::printf("  %-28s %6.3f  %6.3f  %8.3f  %8.3f   %zu\n", name.c_str(), m.ndcg / n, m.mrr / n, m.recall / n,
                    m.top1 / n, m.n);
    };
    const char* header = "  %-28s nDCG@10     MRR  Recall@10  Top hit   queries\n";

    if (sweep) {
        std::printf("Development questions only (used to choose the fusion settings)\n");
        std::printf(header, "");
        for (int w = 0; w <= 10; ++w) {
            SearchOptions o;
            o.semanticWeight = w / 10.0;
            char name[32];
            std::snprintf(name, sizeof name, "weighted, semantic %.1f", o.semanticWeight);
            print(name, run(o, "dev", ""));
        }
        SearchOptions o;
        o.fusion = Fusion::ReciprocalRank;
        print("reciprocal rank fusion", run(o, "dev", ""));
        std::printf("\nDevelopment questions whose first hybrid result is not a labelled answer\n");
        for (auto& q : queries) {
            if (q.split != "dev") continue;
            auto hits = engine.search(view, q.text, q.vec, {});
            if (!hits.empty() && q.relevant.contains(hits[0].id)) continue;
            std::printf("  %s\n    got   ", q.text.c_str());
            for (size_t i = 0; i < std::min<size_t>(3, hits.size()); ++i) std::printf(" %s", hits[i].id.c_str());
            std::printf("\n    wanted");
            for (auto& id : q.relevant) std::printf(" %s", id.c_str());
            std::printf("\n");
        }
        return 0;
    }
    const std::pair<const char*, const char*> kSplits[] = {
        {"rounds", "Nine rounds of 30 written by another language model, graded by hand (repeats left out)"},
        {"ai-2", "Written by another language model (one source document each)"},
        {"ai-1", "Written by another language model, earlier (one source document each)"},
        {"everyday", "Everyday wording, by the author of the glossary"},
        {"blind", "Second round of questions"},
        {"final", "First round of questions"},
        {"test", "First held-out questions"},
        {"dev", "Development questions, used to choose settings"}};
    for (auto& [split, title] : kSplits) {
        std::printf("%s\n", title);
        std::printf(header, "");
        for (Mode mode : {Mode::Keyword, Mode::Semantic, Mode::Hybrid}) {
            SearchOptions o;
            o.mode = mode;
            print(modeName(mode), run(o, split, ""));
        }
    }
    std::printf("All questions outside the development set, by kind\n");
    std::printf(header, "");
    for (const char* type : {"paraphrase", "keyword", "mixed"})
        for (Mode mode : {Mode::Keyword, Mode::Semantic, Mode::Hybrid}) {
            SearchOptions o;
            o.mode = mode;
            Metrics m;
            for (const char* split : {"everyday", "blind", "final", "test"}) {
                const Metrics part = run(o, split, type);
                m.ndcg += part.ndcg;
                m.mrr += part.mrr;
                m.recall += part.recall;
                m.top1 += part.top1;
                m.n += part.n;
            }
            print(std::string(type) + ", " + modeName(mode), m);
        }
    return 0;
}

}  // namespace vs
