// Finding answers, and noticing that there is none, measured on SQuAD 2.0. The figures are those of the
// official evaluation script: articles, case and punctuation do not count, words are compared as a bag.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <map>
#include <mutex>

#include "app.hpp"
#include "json.hpp"
#include "text.hpp"

namespace vs {
namespace {

std::vector<std::string> wordsOf(std::string_view text) {
    std::vector<std::string> out(1);
    for (char c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        const bool mark = (c > ' ' && c < '0') || (c > '9' && c < 'a') || (c > 'z' && c < 0x7f);
        if (mark) continue;
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') out.emplace_back();
        else out.back() += c;
    }
    std::erase_if(out, [](const std::string& w) { return w.empty() || w == "a" || w == "an" || w == "the"; });
    return out;
}

double overlap(const std::vector<std::string>& got, const std::vector<std::string>& wanted) {
    if (got.empty() || wanted.empty()) return got == wanted;
    std::map<std::string, int> left;
    for (auto& w : wanted) ++left[w];
    int same = 0;
    for (auto& w : got) same += left[w]-- > 0;
    if (!same) return 0;
    const double precision = double(same) / double(got.size()), recall = double(same) / double(wanted.size());
    return 2 * precision * recall / (precision + recall);
}

}  // namespace

int runSquad(const Embedder& model, ThreadPool& pool, const std::filesystem::path& file, const std::filesystem::path& out) {
    if (!model.answers()) throw Error("there is no answer model (models/answer.span)");
    struct Question {
        std::string id, text;
        const std::string* context;
        std::vector<std::string> answers;
        AnswerModel::Answer got = {};
    };
    const auto data = nlohmann::json::parse(readTextFile(file));
    std::vector<std::unique_ptr<std::string>> contexts;
    std::vector<Question> questions;
    for (auto& article : data.at("data"))
        for (auto& paragraph : article.at("paragraphs")) {
            contexts.push_back(std::make_unique<std::string>(paragraph.at("context")));
            for (auto& q : paragraph.at("qas")) {
                questions.push_back({q.at("id"), q.at("question"), contexts.back().get(), {}});
                for (auto& a : q.at("answers")) questions.back().answers.push_back(a.at("text"));
            }
        }
    std::atomic<size_t> done{0};
    pool.parallelFor(questions.size(), [&](size_t i) {
        questions[i].got = model.answers()->find(questions[i].text, {*questions[i].context}, {0})[0];
        if (++done % 1000 == 0) std::fprintf(stderr, "\r%zu of %zu", done.load(), questions.size());
    });
    std::fprintf(stderr, "\r");
    struct Sum {
        double exact = 0, f1 = 0;
        size_t n = 0;
    } has, none;
    nlohmann::json written = nlohmann::json::object();
    for (auto& q : questions) {
        const std::string said = q.got.margin > 0 ? q.context->substr(q.got.begin, q.got.end - q.got.begin) : "";
        const auto got = wordsOf(said);
        double exact = 0, f1 = 0;
        for (auto& a : q.answers) {
            exact = std::max(exact, double(wordsOf(a) == got));
            f1 = std::max(f1, overlap(got, wordsOf(a)));
        }
        if (q.answers.empty()) exact = f1 = said.empty();
        Sum& s = q.answers.empty() ? none : has;
        s.exact += exact;
        s.f1 += f1;
        ++s.n;
        written[q.id] = {{"answer", said}, {"margin", q.got.margin}, {"right", exact > 0}};
    }
    const auto print = [](const char* name, const Sum& s) {
        std::printf("  %-28s %6.1f  %6.1f   %zu\n", name, 100 * s.exact / double(s.n), 100 * s.f1 / double(s.n), s.n);
    };
    std::printf("  %-28s  exact      F1   questions\n", "");
    if (has.n) print("with an answer in the text", has);
    if (none.n) print("without one", none);
    print("all", {has.exact + none.exact, has.f1 + none.f1, has.n + none.n});
    if (!out.empty()) writeFileAtomic(out, [&] { const auto s = written.dump(1); return Bytes(s.begin(), s.end()); }());
    return 0;
}

}  // namespace vs
