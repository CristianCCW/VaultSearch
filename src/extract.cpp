#include "extract.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <utility>

#include "text.hpp"

namespace vs {
namespace {

struct TooMuch : Error {
    using Error::Error;
};

// --- DEFLATE -----------------------------------------------------------------------------

class Bits {
public:
    explicit Bits(std::span<const uint8_t> in) : in_(in) {}
    uint32_t take(int n) {
        while (have_ < n) {
            if (at_ >= in_.size()) throw Error("the compressed data ends too early");
            buffer_ |= static_cast<uint64_t>(in_[at_++]) << have_;
            have_ += 8;
        }
        const auto v = static_cast<uint32_t>(buffer_ & ((uint64_t{1} << n) - 1));
        buffer_ >>= n;
        have_ -= n;
        return v;
    }
    void toByte() { take(have_ % 8); }

private:
    std::span<const uint8_t> in_;
    size_t at_ = 0;
    uint64_t buffer_ = 0;
    int have_ = 0;
};

struct Huffman {
    static constexpr int kMaxBits = 15;
    std::array<uint16_t, kMaxBits + 1> count{};
    std::vector<uint16_t> symbols;

    explicit Huffman(std::span<const uint8_t> lengths) : symbols(lengths.size()) {
        for (uint8_t l : lengths) ++count[l];
        count[0] = 0;
        int left = 1;
        for (int l = 1; l <= kMaxBits; ++l) {
            left = left * 2 - count[static_cast<size_t>(l)];
            if (left < 0) throw Error("the compressed data is damaged");
        }
        std::array<uint16_t, kMaxBits + 2> start{};
        for (size_t l = 1; l <= kMaxBits; ++l) start[l + 1] = static_cast<uint16_t>(start[l] + count[l]);
        for (size_t s = 0; s < lengths.size(); ++s)
            if (lengths[s]) symbols[start[lengths[s]]++] = static_cast<uint16_t>(s);
    }
    size_t next(Bits& in) const {
        int code = 0, first = 0, index = 0;
        for (size_t l = 1; l <= kMaxBits; ++l) {
            code |= static_cast<int>(in.take(1));
            const int n = count[l];
            if (code - n < first) return symbols[static_cast<size_t>(index + code - first)];
            index += n;
            first = (first + n) << 1;
            code <<= 1;
        }
        throw Error("the compressed data is damaged");
    }
};

void inflateBlock(Bits& in, const Huffman& literals, const Huffman& distances, Bytes& out, size_t maxOut) {
    static constexpr uint16_t kLength[] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                           31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr uint8_t kLengthBits[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr uint16_t kDistance[] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                             193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    for (;;) {
        size_t s = literals.next(in);
        if (s == 256) return;
        if (s < 256) {
            if (out.size() >= maxOut) throw TooMuch("the file unpacks to more data than allowed");
            out.push_back(static_cast<uint8_t>(s));
            continue;
        }
        s -= 257;
        if (s >= std::size(kLength)) throw Error("the compressed data is damaged");
        const size_t length = kLength[s] + in.take(kLengthBits[s]);
        const size_t d = distances.next(in);
        if (d >= std::size(kDistance)) throw Error("the compressed data is damaged");
        const size_t distance = kDistance[d] + in.take(d < 4 ? 0 : static_cast<int>(d / 2 - 1));
        if (distance > out.size()) throw Error("the compressed data is damaged");
        if (length > maxOut - out.size()) throw TooMuch("the file unpacks to more data than allowed");
        for (size_t i = 0; i < length; ++i) out.push_back(out[out.size() - distance]);
    }
}

void inflateInto(std::span<const uint8_t> data, Bytes& out, size_t maxOut) {
    Bits in(data);
    for (bool last = false; !last;) {
        last = in.take(1);
        switch (in.take(2)) {
            case 0: {
                in.toByte();
                const uint32_t n = in.take(16), check = in.take(16);
                if ((n ^ check) != 0xFFFF) throw Error("the compressed data is damaged");
                if (n > maxOut - out.size()) throw TooMuch("the file unpacks to more data than allowed");
                for (uint32_t i = 0; i < n; ++i) out.push_back(static_cast<uint8_t>(in.take(8)));
                break;
            }
            case 1: {
                static const Huffman kLiterals = [] {
                    std::array<uint8_t, 288> l;
                    std::fill_n(l.begin(), 144, uint8_t{8});
                    std::fill_n(l.begin() + 144, 112, uint8_t{9});
                    std::fill_n(l.begin() + 256, 24, uint8_t{7});
                    std::fill_n(l.begin() + 280, 8, uint8_t{8});
                    return Huffman(l);
                }();
                static const Huffman kDistances = [] {
                    std::array<uint8_t, 30> l;
                    l.fill(5);
                    return Huffman(l);
                }();
                inflateBlock(in, kLiterals, kDistances, out, maxOut);
                break;
            }
            case 2: {
                static constexpr uint8_t kOrder[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                const size_t literals = in.take(5) + 257, distances = in.take(5) + 1, codes = in.take(4) + 4;
                std::array<uint8_t, 19> codeLengths{};
                for (size_t i = 0; i < codes; ++i) codeLengths[kOrder[i]] = static_cast<uint8_t>(in.take(3));
                const Huffman lengthCode(codeLengths);
                std::vector<uint8_t> lengths;
                while (lengths.size() < literals + distances) {
                    const size_t s = lengthCode.next(in);
                    if (s < 16) {
                        lengths.push_back(static_cast<uint8_t>(s));
                        continue;
                    }
                    if (s == 16 && lengths.empty()) throw Error("the compressed data is damaged");
                    const uint8_t value = s == 16 ? lengths.back() : 0;
                    const size_t n = s == 16 ? 3 + in.take(2) : s == 17 ? 3 + in.take(3) : 11 + in.take(7);
                    lengths.insert(lengths.end(), n, value);
                }
                if (lengths.size() != literals + distances) throw Error("the compressed data is damaged");
                const std::span all(lengths);
                inflateBlock(in, Huffman(all.first(literals)), Huffman(all.subspan(literals)), out, maxOut);
                break;
            }
            default: throw Error("the compressed data is damaged");
        }
    }
}

// --- ZIP ---------------------------------------------------------------------------------

std::optional<std::string> fromZip(std::span<const uint8_t> zip, std::string_view wanted) {
    const auto number = [&](size_t at, int bytes) {
        if (at > zip.size() || zip.size() - at < static_cast<size_t>(bytes)) throw Error("the file is damaged");
        size_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= static_cast<size_t>(zip[at + static_cast<size_t>(i)]) << (8 * i);
        return v;
    };
    if (zip.size() < 22) throw Error("this is not a Word document");
    size_t end = zip.size() - 22;
    while (number(end, 4) != 0x06054b50) {
        if (end == 0 || zip.size() - end > 70000) throw Error("this is not a Word document, or it is protected with a password");
        --end;
    }
    size_t at = number(end + 16, 4);
    for (size_t i = 0, n = number(end + 10, 2); i < n; ++i) {
        if (number(at, 4) != 0x02014b50) throw Error("the file is damaged");
        const size_t method = number(at + 10, 2), size = number(at + 20, 4), nameLength = number(at + 28, 2);
        const size_t skip = nameLength + number(at + 30, 2) + number(at + 32, 2), local = number(at + 42, 4);
        number(at + 46 + nameLength, 0);
        if (std::string_view(reinterpret_cast<const char*>(zip.data()) + at + 46, nameLength) == wanted) {
            const size_t begin = local + 30 + number(local + 26, 2) + number(local + 28, 2);
            if (begin > zip.size() || size > zip.size() - begin) throw Error("the file is damaged");
            const auto data = zip.subspan(begin, size);
            if (method != 0 && method != 8) throw Error("the file uses an unknown compression");
            const Bytes plain = method == 0 ? Bytes(data.begin(), data.end()) : inflate(data, kMaxUnpacked);
            return std::string(plain.begin(), plain.end());
        }
        at += 46 + skip;
    }
    return std::nullopt;
}

// --- Markup ------------------------------------------------------------------------------

struct Entity {
    std::string_view name;
    char32_t code;
};
constexpr Entity kEntities[] = {{"amp", '&'},       {"lt", '<'},        {"gt", '>'},       {"quot", '"'},     {"apos", '\''},
                                {"ndash", 0x2013},  {"mdash", 0x2014}, {"lsquo", 0x2018}, {"rsquo", 0x2019},
                                {"ldquo", 0x201C},  {"rdquo", 0x201D},  {"hellip", 0x2026}, {"bull", 0x2022}, {"middot", 0xB7},
                                {"trade", 0x2122},  {"euro", 0x20AC},   {"larr", 0x2190},  {"rarr", 0x2192},  {"le", 0x2264},    {"ge", 0x2265},
                                {"ne", 0x2260},     {"minus", 0x2212},  {"oelig", 0x153},  {"OElig", 0x152},  {"scaron", 0x161}, {"Scaron", 0x160},
                                {"infin", 0x221E},  {"asymp", 0x2248},  {"prime", 0x2032}, {"permil", 0x2030}, {"sbquo", 0x201A}, {"bdquo", 0x201E},
                                {"ensp", ' '},      {"emsp", ' '},      {"thinsp", ' '},   {"zwnj", 0x200C},  {"zwj", 0x200D}};
// The names of U+00A0 to U+00FF, in order.
constexpr std::string_view kLatin1[] = {
    "nbsp",   "iexcl",  "cent",   "pound",  "curren", "yen",    "brvbar", "sect",   "uml",    "copy",   "ordf",   "laquo",  "not",    "shy",
    "reg",    "macr",   "deg",    "plusmn", "sup2",   "sup3",   "acute",  "micro",  "para",   "middot", "cedil",  "sup1",   "ordm",   "raquo",
    "frac14", "frac12", "frac34", "iquest", "Agrave", "Aacute", "Acirc",  "Atilde", "Auml",   "Aring",  "AElig",  "Ccedil", "Egrave", "Eacute",
    "Ecirc",  "Euml",   "Igrave", "Iacute", "Icirc",  "Iuml",   "ETH",    "Ntilde", "Ograve", "Oacute", "Ocirc",  "Otilde", "Ouml",   "times",
    "Oslash", "Ugrave", "Uacute", "Ucirc",  "Uuml",   "Yacute", "THORN",  "szlig",  "agrave", "aacute", "acirc",  "atilde", "auml",   "aring",
    "aelig",  "ccedil", "egrave", "eacute", "ecirc",  "euml",   "igrave", "iacute", "icirc",  "iuml",   "eth",    "ntilde", "ograve", "oacute",
    "ocirc",  "otilde", "ouml",   "divide", "oslash", "ugrave", "uacute", "ucirc",  "uuml",   "yacute", "thorn",  "yuml"};
static_assert(std::size(kLatin1) == 96);
// Capital and small letters, from U+0391 and U+03B1.
constexpr std::string_view kGreek[] = {"alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta", "iota", "kappa", "lambda", "mu", "nu",
                                       "xi", "omicron", "pi", "rho", "sigmaf", "sigma", "tau", "upsilon", "phi", "chi", "psi", "omega"};

std::string decodeEntities(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const size_t end = s[i] == '&' ? s.substr(i, 12).find(';') : std::string_view::npos;
        if (end == std::string_view::npos) {
            out += s[i++];
            continue;
        }
        std::string_view name = s.substr(i + 1, end - 1);
        char32_t code = 0;
        if (name.starts_with('#')) {
            const bool hex = name.size() > 1 && (name[1] | 0x20) == 'x';
            for (char c : name.substr(hex ? 2 : 1)) {
                const int lower = c | 0x20;
                const int digit = c >= '0' && c <= '9' ? c - '0' : hex && lower >= 'a' && lower <= 'f' ? lower - 'a' + 10 : -1;
                if (digit < 0) {
                    code = 0;
                    break;
                }
                code = code * (hex ? 16 : 10) + static_cast<char32_t>(digit);
            }
            if (code > 0x10FFFF || (code >= 0xD800 && code < 0xE000)) code = 0;
        } else if (!name.empty()) {
            for (auto& e : kEntities)
                if (e.name == name) code = e.code;
            for (size_t k = 0; k < std::size(kLatin1); ++k)
                if (kLatin1[k] == name) code = static_cast<char32_t>(0xA0 + k);
            for (size_t k = 0; k < std::size(kGreek); ++k) {
                if (kGreek[k] == name) code = static_cast<char32_t>(0x3B1 + k);
                else if (kGreek[k].substr(1) == name.substr(1) && (name[0] | 0x20) == kGreek[k][0]) code = static_cast<char32_t>(0x391 + k);
            }
        }
        if (code == 0) {
            out += s[i++];
            continue;
        }
        uni::append(out, code);
        i += end + 1;
    }
    return out;
}

// Calls `text` for runs between tags and `tag` for each tag: its lower-case name (with a
// leading slash when it closes) and whether it closes itself.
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
        i = std::max(i, tag(name, inside.ends_with('/'), i));
    }
}

Extracted fromWord(std::span<const uint8_t> file) {
    // The main part nearly always has this name; if not, the list of relations tells it.
    auto xml = fromZip(file, "word/document.xml");
    if (!xml) {
        const std::string relations = fromZip(file, "_rels/.rels").value_or("");
        bool found = false;
        walkMarkup(relations, [](std::string_view) {}, [&](const std::string&, bool, size_t next) {
            const size_t begin = relations.rfind('<', next - 1);
            const std::string_view tag = std::string_view(relations).substr(begin, next - begin);
            const size_t name = tag.find("Target=\"");
            if (!found && tag.find("/officeDocument\"") != std::string_view::npos && name != std::string_view::npos) {
                found = true;
                std::string_view part = tag.substr(name + 8);
                part = part.substr(0, part.find('"'));
                xml = fromZip(file, part.starts_with('/') ? part.substr(1) : part);
            }
            return next;
        });
    }
    if (!xml) throw Error("this is not a Word document");
    Extracted out;
    bool inText = false;
    int repeated = 0;  // text boxes are stored twice, the second time for old programs, and so is moved text
    walkMarkup(
        *xml, [&](std::string_view s) { if (inText && !repeated) out.text += decodeEntities(s); },
        [&](const std::string& name, bool empty, size_t next) {
            if (name == "mc:fallback" || name == "w:movefrom") repeated += empty ? 0 : 1;
            else if (name == "/mc:fallback" || name == "/w:movefrom") repeated = std::max(0, repeated - 1);
            else if (repeated) return next;
            else if (name == "w:t") inText = !empty;  // deleted text and field codes have other names
            else if (name == "/w:t") inText = false;
            else if (name == "/w:p" || name == "w:br" || name == "w:cr") out.text += '\n';
            else if (name == "w:nobreakhyphen") out.text += '-';
            else if (name == "w:tab" || name == "/w:tc") out.text += ' ';
            return next;
        });
    return out;
}

Extracted fromHtml(std::string_view html) {
    static constexpr std::string_view kInline[] = {"a",    "abbr", "b",   "bdi",  "bdo",   "cite",  "code", "data", "dfn", "em",   "font", "i",
                                                   "img",  "kbd",  "mark", "q",   "s",     "samp",  "small", "span", "strong", "sub", "sup",
                                                   "time", "tt",   "u",   "var",  "wbr",   "label", "ins",  "del"};
    Extracted out;
    bool inTitle = false;
    walkMarkup(
        html,
        [&](std::string_view s) {
            std::string t = decodeEntities(s);
            std::replace_if(t.begin(), t.end(), [](char c) { return c == '\n' || c == '\r' || c == '\t'; }, ' ');
            (inTitle ? out.title : out.text) += t;
        },
        [&](const std::string& name, bool empty, size_t next) {
            if (name == "svg" && empty) return next;
            for (std::string_view skip : {"script", "style", "template", "noscript", "svg"}) {
                if (name != skip) continue;
                const std::string close = "</" + name;
                size_t end = next;
                const auto matches = [&](size_t at) {
                    return std::equal(close.begin(), close.end(), html.begin() + static_cast<ptrdiff_t>(at),
                                      [](char a, char b) { return a == (b >= 'A' && b <= 'Z' ? static_cast<char>(b | 0x20) : b); });
                };
                while (end + close.size() <= html.size() && !matches(end)) ++end;
                return end + close.size() <= html.size() ? end : html.size();
            }
            if (name == "title") inTitle = out.title.empty();
            else if (name == "/title") inTitle = false;
            const std::string_view bare = std::string_view(name).substr(name.starts_with('/') ? 1 : 0);
            if (name == "/td" || name == "/th") out.text += ' ';
            else if (std::find(std::begin(kInline), std::end(kInline), bare) == std::end(kInline)) out.text += '\n';
            return next;
        });
    return out;
}

// Drops control characters and invisible marks, takes ligatures apart, squeezes blanks. Keeps the ends
// of pages, as "\n\f\n" between two pages and "\f" after the last one, if the format has any.
std::string tidy(std::string_view s, bool paged = false) {
    std::string out;
    size_t pages = 0;
    int blanks = 0, breaks = 0;
    for (size_t i = 0; i < s.size();) {
        const char32_t c = uni::next(s, i);
        if (c == '\n') {
            ++breaks;
            continue;
        }
        if (c == '\f' && paged) {
            ++pages;
            continue;
        }
        if (uni::isSpace(c)) {
            ++blanks;
            continue;
        }
        if (uni::isControl(c) || c == 0xAD || c == 0xFEFF || c == 0xFFFD || (c >= 0xE000 && c < 0xF900)) continue;
        if (pages) out += (out.empty() ? "" : "\n") + std::string(std::exchange(pages, 0), '\f') + "\n";
        else if (!out.empty() && breaks) out += breaks > 1 ? "\n\n" : "\n";
        else if (!out.empty() && blanks) out += ' ';
        blanks = breaks = 0;
        static constexpr const char* kLigatures[] = {"ff", "fi", "fl", "ffi", "ffl"};
        if (c >= 0xFB00 && c <= 0xFB04) out += kLigatures[c - 0xFB00];
        else uni::append(out, c == 0x2010 || c == 0x2011 ? U'-' : c);
    }
    if (!out.empty()) out.append(pages, '\f');
    return out;
}

// Text files from Windows programs may be UTF-16; anything else must be UTF-8.
std::string decodeText(std::span<const uint8_t> b) {
    if (b.size() >= 2 && ((b[0] == 0xFF && b[1] == 0xFE) || (b[0] == 0xFE && b[1] == 0xFF))) {
        const size_t low = b[0] == 0xFF ? 0 : 1;
        std::string out;
        char32_t high = 0;
        for (size_t i = 2; i + 1 < b.size(); i += 2) {
            const char32_t u = static_cast<char32_t>(b[i + low] | (b[i + 1 - low] << 8));
            if (u >= 0xD800 && u < 0xDC00) {
                high = u;
            } else if (u >= 0xDC00 && u < 0xE000) {
                uni::append(out, high ? 0x10000 + ((high - 0xD800) << 10) + (u - 0xDC00) : 0xFFFD);
                high = 0;
            } else {
                uni::append(out, u);
            }
        }
        return out;
    }
    if (b.size() >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) b = b.subspan(3);
    std::string out(b.begin(), b.end());
    if (!uni::isValidUtf8(out)) throw Error("the text is neither UTF-8 nor UTF-16");
    return out;
}

}  // namespace

Bytes inflate(std::span<const uint8_t> in, size_t maxOut, bool lenient) {
    Bytes out;
    try {
        inflateInto(in, out, maxOut);
    } catch (const TooMuch&) {
        throw;
    } catch (const Error&) {
        if (!lenient) throw;
    }
    return out;
}

bool canExtract(std::string_view e) {
    return e == ".txt" || e == ".md" || e == ".html" || e == ".htm" || e == ".docx" || e == ".pdf";
}

Extracted extract(std::span<const uint8_t> file, std::string_view extension) {
    if (extension == ".txt" || extension == ".md") return {"", decodeText(file)};
    Extracted out;
    if (extension == ".docx") out = fromWord(file);
    else if (extension == ".pdf") out.text = pdfText(file);
    else if (extension == ".html" || extension == ".htm") out = fromHtml(decodeText(file));
    else throw Error("this kind of file cannot be read");
    out.title = tidy(out.title);
    std::replace(out.title.begin(), out.title.end(), '\n', ' ');
    out.text = tidy(out.text, extension == ".pdf");
    if (out.text.empty()) throw Error("the file contains no text");
    return out;
}

}  // namespace vs
