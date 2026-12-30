#include "glossary.hpp"

#include <algorithm>
#include <optional>

#include "index.hpp"
#include "platform.hpp"
#include "text.hpp"

namespace vs {
namespace {

// Chosen on the development half of the questions, see docs/evaluation.md.
constexpr double kMargin = 0.05, kRamp = 0.45;

std::string trimmed(std::string_view s) {
    const size_t b = s.find_first_not_of(" \t\r"), e = s.find_last_not_of(" \t\r");
    return b == std::string_view::npos ? "" : std::string(s.substr(b, e - b + 1));
}

}  // namespace

std::filesystem::path Glossary::vectorsOf(const std::filesystem::path& file) {
    return std::filesystem::path(file).replace_extension(".vectors");
}

std::vector<Glossary::Entry> Glossary::parse(const std::filesystem::path& file) {
    const std::string text = readTextFile(file);
    if (!uni::isValidUtf8(text)) throw Error("the glossary is not valid UTF-8: " + file.string());
    std::vector<Entry> out;
    size_t lineNo = 0;
    for (size_t pos = 0; pos < text.size();) {
        const size_t end = std::min(text.find('\n', pos), text.size());
        const std::string line = trimmed(std::string_view(text).substr(pos, end - pos));
        pos = end + 1;
        ++lineNo;
        if (line.empty() || line[0] == '#') continue;
        const size_t bar = line.find('|');
        Entry e;
        e.terms = trimmed(std::string_view(line).substr(0, bar));
        for (size_t at = bar; at < line.size();) {
            const size_t next = std::min(line.find(';', at + 1), line.size());
            std::string phrase = trimmed(std::string_view(line).substr(at + 1, next - at - 1));
            if (!phrase.empty()) e.phrases.push_back(std::move(phrase));
            at = next;
        }
        if (e.terms.empty() || e.phrases.empty())
            throw Error(file.string() + ":" + std::to_string(lineNo) + ": expected \"terms | phrase; phrase\"");
        out.push_back(std::move(e));
    }
    return out;
}

Glossary::Glossary(const std::filesystem::path& file, const Embedder& model) : entries_(parse(file)) {
    std::optional<VectorCache> known;
    try {
        known = VectorCache::load(vectorsOf(file), model);
    } catch (const Error&) {
        // Missing or made by another model: everything is computed, which takes about a second.
    }
    const auto vector = [&](const std::string& text) {
        const std::vector<float>* v = known ? known->find(text) : nullptr;
        return v ? *v : model.embedQuestion(text);
    };
    for (Entry& e : entries_) {
        e.vector = vector(e.terms);
        model.weigh(e.vector);
        for (auto& p : e.phrases) {
            const auto v = vector(p);
            e.phraseVectors.insert(e.phraseVectors.end(), v.begin(), v.end());
        }
    }
}

Glossary::Match Glossary::closest(const std::vector<float>& question, const Embedder& model) const {
    Match best;
    for (const Entry& e : entries_)
        for (size_t i = 0; i < e.phrases.size(); ++i) {
            const double s = model.relevance(simd::dot(question.data(), &e.phraseVectors[i * question.size()], question.size()));
            if (s > best.similarity) best = {&e.terms, &e.vector, s, 0};
        }
    return best;
}

void Glossary::link(std::vector<float>& question, Match& match, double best) {
    if (!match.terms) return;
    match.weight = std::clamp((match.similarity - best - kMargin) / kRamp, 0.0, 1.0);
    // The weights add up to one, so similarities stay on the same scale.
    const auto own = static_cast<float>(1 / (1 + match.weight)), added = 1 - own;
    for (size_t i = 0; i < question.size(); ++i) question[i] = own * question[i] + added * (*match.vector)[i];
}

void Glossary::pack(const std::filesystem::path& file, const Embedder& model) {
    VectorCache c;
    for (const Entry& e : parse(file)) {
        c.add(e.terms, model.embedQuestion(e.terms));
        for (auto& p : e.phrases) c.add(p, model.embedQuestion(p));
    }
    c.save(vectorsOf(file), model);
}

}  // namespace vs
