// Reads the text of PDF, Word and web pages. The files are untrusted: everything is
// bounds-checked, and the amount of unpacked data is limited.
#pragma once
#include <span>
#include <string>
#include <string_view>

#include "platform.hpp"

namespace vs {

struct Extracted {
    std::string title;  // empty if the file names none
    std::string text;   // UTF-8, paragraphs separated by line breaks; a form feed ends each page of a PDF
};

// The kinds of file that `extract` reads, by lower-case extension: .txt .md .html .htm .docx .pdf
bool canExtract(std::string_view extension);
// Throws Error with a reason fit for the user when a file is damaged, encrypted or without text.
Extracted extract(std::span<const uint8_t> file, std::string_view extension);

// For the formats above and their tests.
inline constexpr size_t kMaxUnpacked = 256 << 20;
// Raw DEFLATE (RFC 1951). Stops at the end of damaged data and returns what came before if `lenient`.
Bytes inflate(std::span<const uint8_t> in, size_t maxOut, bool lenient = false);
std::string pdfText(std::span<const uint8_t> file);

}  // namespace vs
