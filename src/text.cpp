#include "text.hpp"

#include <algorithm>
#include <iterator>
#include <unordered_set>

namespace vs {
namespace uni {
namespace {

struct FoldEntry {
    char32_t cp;
    char32_t to[4];
};
struct CodeRange {
    char32_t lo, hi;
};
#include "unicode_tables.inc"

template <size_t N>
bool inRanges(const CodeRange (&t)[N], char32_t c) {
    auto it = std::upper_bound(std::begin(t), std::end(t), c, [](char32_t v, const CodeRange& r) { return v < r.lo; });
    return it != std::begin(t) && c <= std::prev(it)->hi;
}

}  // namespace

char32_t next(std::string_view s, size_t& i) {
    auto b = [&](size_t k) { return static_cast<uint8_t>(s[k]); };
    uint8_t c = b(i++);
    if (c < 0x80) return c;
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
    if (c < 0xC2 || c > 0xF4 || i + static_cast<size_t>(extra) > s.size()) return 0xFFFD;
    char32_t cp = c & (0x3F >> extra);
    for (int k = 0; k < extra; ++k) {
        uint8_t t = b(i + static_cast<size_t>(k));
        if ((t & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | (t & 0x3F);
    }
    static constexpr char32_t kMin[] = {0, 0x80, 0x800, 0x10000};
    if (cp < kMin[extra] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return 0xFFFD;
    i += static_cast<size_t>(extra);
    return cp;
}

void append(std::string& out, char32_t c) {
    auto put = [&](char32_t v) { out.push_back(static_cast<char>(v)); };
    if (c < 0x80) {
        put(c);
    } else if (c < 0x800) {
        put(0xC0 | (c >> 6));
        put(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        put(0xE0 | (c >> 12));
        put(0x80 | ((c >> 6) & 0x3F));
        put(0x80 | (c & 0x3F));
    } else {
        put(0xF0 | (c >> 18));
        put(0x80 | ((c >> 12) & 0x3F));
        put(0x80 | ((c >> 6) & 0x3F));
        put(0x80 | (c & 0x3F));
    }
}

void fold(char32_t c, std::u32string& out) {
    if (c < 0x80) {
        out.push_back(c >= 'A' && c <= 'Z' ? c + 32 : c);
        return;
    }
    if (c >= 0xAC00 && c <= 0xD7A3) {  // Hangul syllables decompose arithmetically
        char32_t s = c - 0xAC00;
        out.push_back(0x1100 + s / 588);
        out.push_back(0x1161 + s % 588 / 28);
        if (s % 28) out.push_back(0x11A7 + s % 28);
        return;
    }
    if (inRanges(kMark, c)) return;
    auto it = std::lower_bound(std::begin(kFold), std::end(kFold), c,
                               [](const FoldEntry& e, char32_t v) { return e.cp < v; });
    if (it == std::end(kFold) || it->cp != c) {
        out.push_back(c);
        return;
    }
    for (char32_t t : it->to)
        if (t) out.push_back(t);
}

bool isPunct(char32_t c) {
    if (c < 0x80) return (c >= 33 && c <= 47) || (c >= 58 && c <= 64) || (c >= 91 && c <= 96) || (c >= 123 && c <= 126);
    return inRanges(kPunct, c);
}
bool isAlnum(char32_t c) {
    if (c < 0x80) return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    return inRanges(kAlnum, c);
}
bool isControl(char32_t c) { return c != '\t' && c != '\n' && c != '\r' && inRanges(kControl, c); }
bool isSpace(char32_t c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x2028 || c == 0x2029 || inRanges(kSpace, c);
}
bool isCjk(char32_t c) {
    return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x20000 && c <= 0x2A6DF) ||
           (c >= 0x2A700 && c <= 0x2B73F) || (c >= 0x2B740 && c <= 0x2B81F) || (c >= 0x2B920 && c <= 0x2CEAF) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x2F800 && c <= 0x2FA1F);
}

bool isValidUtf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        size_t start = i;
        if (next(s, i) == 0xFFFD && s.substr(start, 3) != "\xEF\xBF\xBD") return false;
    }
    return true;
}

}  // namespace uni

// ---- Porter stemmer (M.F. Porter, 1980) ----

namespace {

class Porter {
public:
    explicit Porter(std::string w) : b(std::move(w)) {}

    std::string run() {
        if (b.size() <= 2) return b;
        step1();
        step2();
        step3();
        step4();
        step5();
        return b;
    }

private:
    std::string b;
    size_t j = 0;  // stem length once ends() has matched

    bool cons(size_t i) const {
        switch (b[i]) {
            case 'a': case 'e': case 'i': case 'o': case 'u': return false;
            case 'y': return i == 0 || !cons(i - 1);
            default: return true;
        }
    }
    int measure() const {
        int n = 0;
        size_t i = 0;
        while (i < j && cons(i)) ++i;
        for (;;) {
            while (i < j && !cons(i)) ++i;
            if (i >= j) return n;
            ++n;
            while (i < j && cons(i)) ++i;
            if (i >= j) return n;
        }
    }
    bool vowelInStem() const {
        for (size_t i = 0; i < j; ++i)
            if (!cons(i)) return true;
        return false;
    }
    bool doubleCons() const {
        size_t n = b.size();
        return n >= 2 && b[n - 1] == b[n - 2] && cons(n - 1);
    }
    bool cvc(size_t n) const {  // consonant-vowel-consonant ending at length n, last not w/x/y
        if (n < 3 || !cons(n - 1) || cons(n - 2) || !cons(n - 3)) return false;
        char c = b[n - 1];
        return c != 'w' && c != 'x' && c != 'y';
    }
    bool ends(std::string_view s) {
        if (!b.ends_with(s)) return false;
        j = b.size() - s.size();
        return true;
    }
    void set(std::string_view s) {
        b.resize(j);
        b += s;
    }
    void replaceIfMeasure(std::string_view s) {
        if (measure() > 0) set(s);
    }

    void step1() {
        if (b.back() == 's') {
            if (ends("sses")) set("ss");
            else if (ends("ies")) set("i");
            else if (b[b.size() - 2] != 's') b.pop_back();
        }
        if (ends("eed")) {
            if (measure() > 0) b.pop_back();
        } else if ((ends("ed") || ends("ing")) && vowelInStem()) {
            b.resize(j);
            if (ends("at") || ends("bl") || ends("iz")) {
                b += 'e';
            } else if (doubleCons()) {
                char c = b.back();
                if (c != 'l' && c != 's' && c != 'z') b.pop_back();
            } else {
                j = b.size();
                if (measure() == 1 && cvc(b.size())) b += 'e';
            }
        }
        if (ends("y") && vowelInStem()) b.back() = 'i';
    }
    void step2() {
        static constexpr std::pair<std::string_view, std::string_view> kRules[] = {
            {"ational", "ate"}, {"tional", "tion"}, {"enci", "ence"},   {"anci", "ance"},   {"izer", "ize"},
            {"bli", "ble"},     {"alli", "al"},     {"entli", "ent"},   {"eli", "e"},       {"ousli", "ous"},
            {"ization", "ize"}, {"ation", "ate"},   {"ator", "ate"},    {"alism", "al"},    {"iveness", "ive"},
            {"fulness", "ful"}, {"ousness", "ous"}, {"aliti", "al"},    {"iviti", "ive"},   {"biliti", "ble"},
            {"logi", "log"}};
        apply(kRules);
    }
    void step3() {
        static constexpr std::pair<std::string_view, std::string_view> kRules[] = {
            {"icate", "ic"}, {"ative", ""}, {"alize", "al"}, {"iciti", "ic"}, {"ical", "ic"}, {"ful", ""}, {"ness", ""}};
        apply(kRules);
    }
    template <size_t N>
    void apply(const std::pair<std::string_view, std::string_view> (&rules)[N]) {
        for (auto& [from, to] : rules)
            if (ends(from)) return replaceIfMeasure(to);
    }
    void step4() {
        static constexpr std::string_view kSuffixes[] = {"al",   "ance", "ence", "er",  "ic",  "able", "ible",
                                                         "ant",  "ement", "ment", "ent", "ion", "ou",   "ism",
                                                         "ate",  "iti",  "ous",  "ive", "ize"};
        for (auto s : kSuffixes) {
            if (!ends(s)) continue;
            if (s == "ion" && !(j > 0 && (b[j - 1] == 's' || b[j - 1] == 't'))) return;
            if (measure() > 1) b.resize(j);
            return;
        }
    }
    void step5() {
        if (b.back() == 'e') {
            j = b.size() - 1;
            int m = measure();
            if (m > 1 || (m == 1 && !cvc(b.size() - 1))) b.pop_back();
        }
        j = b.size();
        if (b.back() == 'l' && doubleCons() && measure() > 1) b.pop_back();
    }
};

const std::unordered_set<std::string_view>& stopWords() {
    static const std::unordered_set<std::string_view> kWords = {
        "a",    "about", "after", "all",  "also",  "am",    "an",    "and",   "any",   "are",   "as",    "at",
        "be",   "been",  "being", "but",  "by",    "can",   "could", "did",   "do",    "does",  "doing", "for",
        "from", "had",   "has",   "have", "having", "he",   "her",   "his",   "how",   "i",     "if",    "in",
        "into", "is",    "it",    "its",  "me",    "my",    "no",    "nor",   "not",   "of",    "on",    "or",
        "our",  "ours",  "she",   "should", "so",  "some",  "such",  "than",  "that",  "the",   "their", "them",
        "then", "there", "these", "they", "this",  "those", "to",    "too",   "us",    "was",   "we",    "were",
        "what", "when",  "where", "which", "while", "who",  "whom",  "why",   "will",  "with",  "would", "you",
        "your"};
    return kWords;
}

bool isAsciiAlpha(std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}
bool isDigits(std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

struct Run {  // maximal run of alphanumerics
    std::string text;
    uint32_t begin, end;
};

std::string_view stripZeros(std::string_view s) {
    if (!isDigits(s)) return s;
    size_t k = std::min(s.find_first_not_of('0'), s.size() - 1);
    return s.substr(k);
}

}  // namespace

std::string porterStem(std::string w) { return Porter(std::move(w)).run(); }

std::vector<Term> analyze(std::string_view text) {
    std::vector<Run> runs;
    {
        std::u32string folded;
        bool open = false;
        for (size_t i = 0; i < text.size();) {
            size_t at = i;
            char32_t c = uni::next(text, i);
            if (!uni::isAlnum(c)) {
                // An apostrophe inside a word ("don't", "user's") ends the run like any other mark.
                folded.clear();
                uni::fold(c, folded);
                if (folded.empty() && open) runs.back().end = static_cast<uint32_t>(i);  // combining accent
                else open = false;
                continue;
            }
            // CJK has no spaces between words, so index each ideograph.
            if (!open || uni::isCjk(c)) runs.push_back({{}, static_cast<uint32_t>(at), 0});
            folded.clear();
            uni::fold(c, folded);
            for (char32_t f : folded) uni::append(runs.back().text, f);
            runs.back().end = static_cast<uint32_t>(i);
            open = !uni::isCjk(c);
        }
    }

    std::vector<Term> out;
    auto addWord = [&](const Run& r) {
        if (r.text.empty() || stopWords().contains(r.text)) return;
        out.push_back({isAsciiAlpha(r.text) ? porterStem(r.text) : r.text, r.begin, r.end, false});
    };
    auto joiner = [&](size_t a) -> char {  // the single character linking run a to run a+1, or 0
        if (a + 1 >= runs.size()) return 0;
        const std::string_view between = text.substr(runs[a].end, runs[a + 1].begin - runs[a].end);
        if (between == "\u2010" || between == "\u2011") return '-';  // Word's hyphens, also the one that does not break
        if (between.size() != 1) return 0;
        char c = text[runs[a].end];
        return c == '-' || c == '.' || c == '_' || c == '/' || c == '(' ? c : 0;
    };

    for (size_t i = 0; i < runs.size();) {
        size_t last = i;
        bool digits = isDigits(runs[i].text) || std::any_of(runs[i].text.begin(), runs[i].text.end(),
                                                            [](char c) { return c >= '0' && c <= '9'; });
        bool hyphenOnly = true;
        std::string id(stripZeros(runs[i].text)), joined = runs[i].text;
        uint32_t end = runs[i].end;
        for (char j; (j = joiner(last)) != 0;) {
            const Run& nx = runs[last + 1];
            bool nxDigits = std::any_of(nx.text.begin(), nx.text.end(), [](char c) { return c >= '0' && c <= '9'; });
            if (j == '(') {  // control enhancement: only "(12)" after something that has digits
                if (!digits || !isDigits(nx.text) || nx.end >= text.size() || text[nx.end] != ')') break;
            }
            id += j;
            id += stripZeros(nx.text);
            if (j == '(') id += ')';
            joined += nx.text;
            digits |= nxDigits;
            hyphenOnly &= j == '-';
            ++last;
            end = nx.end + (j == '(' ? 1 : 0);
            if (j == '(') break;
        }
        if (last == i) {
            addWord(runs[i]);
        } else if (digits) {
            if (id.size() <= 64) out.push_back({id, runs[i].begin, end, true});
            for (size_t k = i; k <= last; ++k)
                if (runs[k].text.size() >= 3 || (runs[k].text.size() == 2 && isAsciiAlpha(runs[k].text))) addWord(runs[k]);
        } else {
            for (size_t k = i; k <= last; ++k) addWord(runs[k]);
            // "multi-factor" also matches "multifactor"
            if (hyphenOnly && last == i + 1 && isAsciiAlpha(joined))
                out.push_back({porterStem(joined), runs[i].begin, end, false});
        }
        i = last + 1;
    }
    return out;
}

}  // namespace vs
