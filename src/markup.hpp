// Tags and text of HTML and XML, for the readers of web pages and Office files.
#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

#include "extract.hpp"
#include "text.hpp"

namespace vs {

std::string decodeEntities(std::string_view s);

// Calls `text` for runs between tags and `tag` for each tag: its lower-case name (with a
// leading slash when it closes), all of the tag between its brackets, and where the text goes on. `tag` returns
// where to read on.
template <class Text, class Tag>
void walkMarkup(std::string_view s, const Text& text, const Tag& tag) {
    for (size_t i = 0; i < s.size();) {
        const size_t lt = std::min(s.find('<', i), s.size());
        if (lt > i) text(s.substr(i, lt - i));
        if (lt == s.size()) return;
        if (s.substr(lt).starts_with("<!--")) {
            const size_t end = s.find("-->", lt);
            i = end == std::string_view::npos ? s.size() : end + 3;
            continue;
        }
        if (lt + 1 < s.size() && !(std::isalpha(static_cast<unsigned char>(s[lt + 1])) || s[lt + 1] == '/' || s[lt + 1] == '!' ||
                                   s[lt + 1] == '?')) {
            text(s.substr(lt, 1));  // a bare "<" in running text
            i = lt + 1;
            continue;
        }
        size_t gt = lt + 1;
        char last = 0;  // a quote counts only after "="; a stray one must not swallow the text behind it
        for (char quote = 0; gt < s.size() && (quote || s[gt] != '>'); ++gt) {
            if (quote ? s[gt] == quote : last == '=' && (s[gt] == '"' || s[gt] == '\'')) quote = quote ? '\0' : s[gt];
            if (!uni::isSpace(static_cast<uint8_t>(s[gt]))) last = s[gt];
        }
        const std::string_view inside = s.substr(lt + 1, gt - lt - 1);
        std::string name(inside.substr(0, inside.find_first_of(" \t\r\n/", 1)));
        std::transform(name.begin(), name.end(), name.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c | 0x20) : c; });
        i = std::min(gt + 1, s.size());
        i = std::max(i, tag(name, inside, i));
    }
}

// office.cpp: .docx, .pptx, .xlsx and the same with macros, which are never run; and tables as text.
bool isOffice(std::string_view extension);
Extracted fromOffice(std::span<const uint8_t> file, std::string_view extension);
std::string fromCsv(std::string_view text);

}  // namespace vs
