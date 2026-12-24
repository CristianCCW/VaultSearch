// Unicode helpers and the keyword analyzer (tokenize, fold, drop stop words, stem).
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vs {

namespace uni {
// Decodes one code point at `i` and advances. Malformed input yields U+FFFD and advances one byte.
char32_t next(std::string_view s, size_t& i);
void append(std::string& out, char32_t c);
// Lowercase, decompose and strip accents; appends zero or more code points.
void fold(char32_t c, std::u32string& out);
bool isPunct(char32_t c);  // BERT definition: ASCII symbols plus Unicode category P
bool isAlnum(char32_t c);
bool isControl(char32_t c);
bool isSpace(char32_t c);
bool isCjk(char32_t c);
bool isValidUtf8(std::string_view s);
}  // namespace uni

std::string porterStem(std::string w);

struct Term {
    std::string text;
    uint32_t begin = 0, end = 0;  // byte range in the source text
    bool identifier = false;      // a whole compound such as "ac-2(1)"
};

// Index and query text go through the same function. Identifiers such as "AC-2(1)",
// "PR.DS-11" or "INC-2026-014" are kept whole (zero padding removed) as well as split.
std::vector<Term> analyze(std::string_view text);

}  // namespace vs
