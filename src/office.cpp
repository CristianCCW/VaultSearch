// Word, PowerPoint and Excel files (ZIP archives of XML) and comma-separated tables.
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "markup.hpp"

namespace vs {
namespace {

// A few repeated words in a small file may stand for any amount of text.
constexpr size_t kMaxText = 64 << 20;

void add(std::string& out, std::string_view s) {
    if (s.size() > kMaxText - std::min(out.size(), kMaxText)) throw Error("the file unpacks to more data than allowed");
    out += s;
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c | 0x20) : c;
    return out;
}

// --- ZIP ---------------------------------------------------------------------------------

class Zip {
public:
    Zip(std::span<const uint8_t> file, const std::string& kind) : file_(file) {
        static constexpr uint8_t kOld[] = {0xD0, 0xCF, 0x11, 0xE0};
        if (file.size() > 4 && std::equal(std::begin(kOld), std::end(kOld), file.begin()))
            throw Error("this " + kind + " is protected with a password, or of the kind used before 2007");
        if (file.size() < 22) throw Error("this is not a " + kind);
        size_t end = file.size() - 22;
        while (number(end, 4) != 0x06054b50) {
            if (end == 0 || file.size() - end > 70000) throw Error("this is not a " + kind);
            --end;
        }
        size_t at = number(end + 16, 4);
        for (size_t i = 0, n = number(end + 10, 2); i < n; ++i) {
            if (number(at, 4) != 0x02014b50) throw Error("the file is damaged");
            const size_t length = number(at + 28, 2);
            number(at + 46 + length, 0);
            const std::string_view name(reinterpret_cast<const char*>(file.data()) + at + 46, length);
            parts_.try_emplace(lower(name), Part{number(at + 42, 4), number(at + 20, 4), number(at + 10, 2)});
            at += 46 + length + number(at + 30, 2) + number(at + 32, 2);
        }
    }
    // Empty if there is no such part.
    std::optional<std::string> read(std::string_view name) {
        const auto found = parts_.find(lower(name));
        if (found == parts_.end()) return std::nullopt;
        const auto [local, size, method] = found->second;
        const size_t begin = local + 30 + number(local + 26, 2) + number(local + 28, 2);
        if (begin > file_.size() || size > file_.size() - begin) throw Error("the file is damaged");
        if (method != 0 && method != 8) throw Error("the file uses an unknown compression");
        const auto data = file_.subspan(begin, size);
        if (method == 0 && size > left_) throw Error("the file unpacks to more data than allowed");
        const Bytes plain = method == 0 ? Bytes(data.begin(), data.end()) : inflate(data, left_);
        left_ -= plain.size();  // for all parts together: many entries can point to the same data
        return std::string(plain.begin(), plain.end());
    }

private:
    struct Part {
        size_t local, size, method;
    };
    size_t number(size_t at, size_t bytes) const {
        if (at > file_.size() || file_.size() - at < bytes) throw Error("the file is damaged");
        size_t v = 0;
        for (size_t i = 0; i < bytes; ++i) v |= static_cast<size_t>(file_[at + i]) << (8 * i);
        return v;
    }
    std::span<const uint8_t> file_;
    std::unordered_map<std::string, Part> parts_;
    size_t left_ = kMaxUnpacked;
};

// --- XML ---------------------------------------------------------------------------------

// `name` ":id" finds the attribute "id" with any prefix. Empty if there is none.
std::string attribute(std::string_view tag, std::string_view name) {
    for (size_t i = tag.find_first_of(" \t\r\n"); i < tag.size();) {
        const size_t equals = tag.find('=', i), open = tag.find_first_of("\"'", std::min(equals, tag.size()));
        if (open == std::string_view::npos) break;
        const size_t close = tag.find(tag[open], open + 1);
        if (close == std::string_view::npos) break;
        std::string_view key = tag.substr(i, equals - i);
        while (!key.empty() && uni::isSpace(static_cast<uint8_t>(key.front()))) key.remove_prefix(1);
        while (!key.empty() && uni::isSpace(static_cast<uint8_t>(key.back()))) key.remove_suffix(1);
        if (key == name || (name.starts_with(':') && key.ends_with(name))) return decodeEntities(tag.substr(open + 1, close - open - 1));
        i = close + 1;
    }
    return "";
}
bool isTrue(const std::string& v) { return v == "1" || v == "true" || v == "on"; }
size_t toNumber(const std::string& v, size_t otherwise, size_t most) {
    if (v.empty() || v.size() > 9 || v.find_first_not_of("0123456789") != std::string::npos) return otherwise;
    return std::min<size_t>(std::strtoul(v.c_str(), nullptr, 10), most);
}

enum class Tag { Open, Close, Empty };

// Like walkMarkup, with names without their prefix, which each program may choose: <w:p>, <x:row>, <row>.
template <class Text, class OnTag>
void walkXml(std::string_view s, const Text& text, const OnTag& tag) {
    walkMarkup(s, text, [&](const std::string& name, std::string_view inside, size_t next) {
        const bool close = name.starts_with('/');
        const size_t colon = name.find(':');
        tag(std::string_view(name).substr(colon == std::string::npos ? close : colon + 1), inside,
            close ? Tag::Close : inside.ends_with('/') ? Tag::Empty : Tag::Open);
        return next;
    });
}
template <class OnTag>
void walkXml(std::string_view s, const OnTag& tag) {
    walkXml(s, [](std::string_view) {}, tag);
}

struct Relation {
    std::string id, type, part;
};

// What a part refers to. "" stands for the whole file, whose relation "officeDocument" is the main part.
std::vector<Relation> relations(Zip& zip, const std::string& part) {
    const std::string folder = part.substr(0, part.rfind('/') + 1);
    const std::string xml = zip.read(folder + "_rels/" + part.substr(folder.size()) + ".rels").value_or("");
    std::vector<Relation> out;
    walkXml(xml, [&](std::string_view name, std::string_view tag, Tag kind) {
        if (name != "relationship" || kind == Tag::Close || attribute(tag, "TargetMode") == "External") return;
        const std::string type = attribute(tag, "Type"), target = attribute(tag, "Target");
        std::vector<std::string> path;
        const std::string whole = target.starts_with('/') ? target : folder + target;
        for (size_t i = 0; i <= whole.size();) {
            const size_t slash = std::min(whole.find('/', i), whole.size());
            const std::string step = whole.substr(i, slash - i);
            if (step == ".." && !path.empty()) path.pop_back();
            else if (!step.empty() && step != "." && step != "..") path.push_back(step);
            i = slash + 1;
        }
        std::string joined;
        for (auto& p : path) joined += (joined.empty() ? "" : "/") + p;
        out.push_back({attribute(tag, "Id"), type.substr(type.rfind('/') + 1), std::move(joined)});
    });
    return out;
}

// --- Tables ------------------------------------------------------------------------------

enum class Cell { Text, Number, Date };  // a year counts as a date, because years head columns

struct Entry {
    size_t column;
    std::string text;
    Cell kind;
};
using Row = std::vector<Entry>;

Cell kindOf(std::string_view s) {
    size_t digits = 0, letters = 0;
    for (char c : s) {
        digits += c >= '0' && c <= '9';
        letters += std::isalpha(static_cast<unsigned char>(c)) != 0;
    }
    if (digits == 0 || letters > 3) return Cell::Text;
    if (digits == 4 && s.size() == 4 && (s.starts_with("19") || s.starts_with("20"))) return Cell::Date;
    const bool date = digits >= 3 && std::count_if(s.begin(), s.end(), [](char c) { return c == '/' || c == '-' || c == '.'; }) == 2 &&
                      s.front() >= '0' && s.front() <= '9';
    return date ? Cell::Date : letters && !(s.front() >= '0' && s.front() <= '9') ? Cell::Text : Cell::Number;
}

// Writes a table so that each row makes sense without the others, because a passage may begin at any of them:
//   Item: Price: ..., Delivery: ...    the first cell names the row, the others follow the names of their columns.
// Of the ways tried, language models found the answer in this one most often.
class Table {
public:
    void row(Row r, size_t number) {
        std::erase_if(r, [](const Entry& e) { return e.text.find_first_not_of(" \n\t") == std::string::npos; });
        for (auto& e : r)
            if (e.text.size() <= kMaxCell) std::replace(e.text.begin(), e.text.end(), '\n', ' ');
        if (r.empty()) return;
        if (!block_.empty() && number != last_ + 1) flush();
        last_ = number;
        block_.push_back(std::move(r));
    }
    std::string text() {
        flush();
        names_.clear();
        return std::exchange(out_, {});
    }

private:
    static constexpr size_t kMaxName = 60, kMaxCell = 400;

    // Whether row `at` of the block names the columns of those below it.
    bool isHeader(size_t at) const {
        const Row& r = block_[at];
        if (r.size() < 2 || at + 1 == block_.size()) return false;
        bool allText = true;
        for (auto& e : r) {
            if (e.kind == Cell::Number || e.text.size() > kMaxName) return false;
            allText &= e.kind == Cell::Text;
        }
        // Certain if a word stands above values. With two columns, one such row may be a list of properties.
        struct Count {
            size_t all = 0, numbers = 0, dates = 0;
        };
        std::unordered_map<size_t, Count> below;
        for (size_t i = at + 1; i < std::min(block_.size(), at + 200); ++i)
            for (auto& e : block_[i]) {
                Count& c = below[e.column];
                ++c.all;
                c.numbers += e.kind == Cell::Number;
                c.dates += e.kind == Cell::Date;
            }
        for (size_t k = 1; k < r.size(); ++k) {
            const Count& c = below[r[k].column];
            const size_t values = c.numbers + (r[k].kind == Cell::Text ? c.dates : 0);
            if (values >= (r.size() == 2 ? 2u : 1u) && values * 5 >= c.all * 4) return true;
        }
        return names_.empty() && allText && r.size() >= 3;
    }
    void flush() {
        size_t i = 0;
        for (; i < block_.size() && block_[i].size() == 1; ++i) line(block_[i]);  // the title of the table
        if (i < block_.size() && isHeader(i)) {
            const Row header = std::move(block_[i++]);
            names_.clear();
            for (size_t k = 0; k < header.size(); ++k) {
                add(out_, (k ? ", " : "") + header[k].text);
                if (k) names_[header[k].column] = header[k].text;  // not the first: "Laptop" says itself that it is an item
            }
            add(out_, "\n");
        }
        for (; i < block_.size(); ++i) line(block_[i]);
        block_.clear();
        add(out_, "\n");
    }
    void line(const Row& r) {
        // A page laid out with a table, not a table: its cells are paragraphs.
        const bool layout = std::any_of(r.begin(), r.end(), [](const Entry& e) { return e.text.size() > kMaxCell; });
        bool named = false;
        for (size_t k = 0; k < r.size(); ++k) {
            if (layout) {
                add(out_, r[k].text);
                add(out_, "\n");
                continue;
            }
            if (k) add(out_, k == 1 && !named ? ": " : ", ");
            const auto name = names_.find(r[k].column);
            if (name != names_.end()) add(out_, name->second + ": ");
            named |= name != names_.end();
            add(out_, r[k].text);
        }
        if (layout) return;
        const char end = r.back().text.back();
        add(out_, r.size() > 1 && end != '.' && end != '!' && end != '?' ? ".\n" : "\n");
    }

    std::vector<Row> block_;  // rows without an empty one between them
    std::unordered_map<size_t, std::string> names_;  // of the columns, but the first
    std::string out_;
    size_t last_ = 0;
};

// The tables that are open while reading a Word file or a slide. A table can be inside a cell of another.
class Tables {
public:
    explicit Tables(std::string& out) : out_(out) {}
    std::string& text() { return open_.empty() ? out_ : open_.back().cell; }
    bool on(std::string_view name, std::string_view tag, Tag kind) {
        if (name == "tbl") {
            if (kind == Tag::Open) open_.emplace_back();
            else if (kind == Tag::Close && !open_.empty()) {
                std::string done = open_.back().table.text();
                open_.pop_back();
                add(text(), "\n" + done);
            }
        } else if (open_.empty()) {
            return false;
        } else if (Open& t = open_.back(); name == "tr" && kind == Tag::Close) {
            t.table.row(std::exchange(t.row, {}), ++t.rows);
            t.column = 0;
        } else if (name == "gridspan") {
            t.span = toNumber(attribute(tag, ":val"), 1, 100);
        } else if (name == "tc" && kind == Tag::Open) {
            t.cell.clear();
            t.span = toNumber(attribute(tag, "gridSpan"), 1, 100);
        } else if (name == "tc" && kind == Tag::Close) {
            while (!t.cell.empty() && uni::isSpace(static_cast<uint8_t>(t.cell.back()))) t.cell.pop_back();
            t.row.push_back({t.column, t.cell, kindOf(t.cell)});
            t.cell.clear();
            t.column += std::max<size_t>(t.span, 1);
        } else {
            return false;
        }
        return true;
    }
    void finish() {
        while (!open_.empty()) {
            std::string left = std::move(open_.back().cell);
            open_.pop_back();
            add(text(), left);
        }
    }

private:
    struct Open {
        Table table;
        Row row;
        std::string cell = {};
        size_t column = 0, rows = 0, span = 1;
    };
    std::string& out_;
    std::vector<Open> open_;
};

// --- Word --------------------------------------------------------------------------------

std::string wordText(std::string_view xml) {
    std::string out;
    Tables tables(out);
    bool inText = false, hidden = false;
    int repeated = 0;  // text boxes are stored twice, the second time for old programs, and so is moved text
    walkXml(
        xml, [&](std::string_view s) { if (inText && !hidden && !repeated) add(tables.text(), decodeEntities(s)); },
        [&](std::string_view name, std::string_view tag, Tag kind) {
            if (name == "fallback" || name == "movefrom") repeated = std::max(0, repeated + (kind == Tag::Open ? 1 : kind == Tag::Close ? -1 : 0));
            else if (repeated || tables.on(name, tag, kind)) return;
            else if (name == "t") inText = kind == Tag::Open;  // deleted text and field codes have other names
            else if (name == "r" && kind == Tag::Open) hidden = false;
            else if (name == "vanish") hidden = attribute(tag, ":val").empty() || isTrue(attribute(tag, ":val"));
            else if ((name == "p" && kind == Tag::Close) || ((name == "br" || name == "cr") && kind != Tag::Close)) add(tables.text(), "\n");
            else if (name == "nobreakhyphen") add(tables.text(), "-");
            else if (name == "tab") add(tables.text(), " ");
        });
    tables.finish();
    return out;
}

std::string fromWord(Zip& zip, const std::string& main) {
    std::string out = wordText(zip.read(main).value_or(""));
    const auto parts = relations(zip, main);
    for (const char* notes : {"footnotes", "endnotes"})
        for (auto& r : parts)
            if (r.type == notes) add(out, "\n" + wordText(zip.read(r.part).value_or("")));
    // Headers and footers once, whatever the number of sections, and without the page numbers.
    std::vector<std::string> seen;
    for (auto& r : parts) {
        if (r.type != "header" && r.type != "footer") continue;
        const std::string text = wordText(zip.read(r.part).value_or(""));
        for (size_t i = 0; i < text.size();) {
            const size_t end = std::min(text.find('\n', i), text.size());
            const std::string line = text.substr(i, end - i);
            i = end + 1;
            std::string word, rest;  // letters other than "Page 1 of 3"
            for (char c : lower(line) + " ") {
                if (std::isalpha(static_cast<unsigned char>(c)) || static_cast<unsigned char>(c) >= 0x80) word += c;
                else if (const std::string w = std::exchange(word, {}); w != "page" && w != "of") rest += w;
            }
            if (rest.empty() || seen.size() >= 100 || std::find(seen.begin(), seen.end(), line) != seen.end()) continue;
            seen.push_back(line);
            add(out, "\n" + line);
        }
    }
    return out;
}

// --- PowerPoint --------------------------------------------------------------------------

// The text of a slide, its notes, a diagram, or the shapes on a sheet.
std::string shapesText(std::string_view xml) {
    std::string out;
    Tables tables(out);
    bool inText = false, skipShape = false, skipField = false;
    walkXml(
        xml, [&](std::string_view s) { if (inText && !skipShape && !skipField) add(tables.text(), decodeEntities(s)); },
        [&](std::string_view name, std::string_view tag, Tag kind) {
            if (name == "sp" || name == "graphicframe") skipShape = false;
            else if (name == "cnvpr") skipShape = isTrue(attribute(tag, "hidden"));
            else if (name == "ph") {
                const std::string type = attribute(tag, "type");  // the same on every slide
                skipShape |= type == "sldNum" || type == "dt" || type == "ftr" || type == "hdr" || type == "sldImg";
            } else if (name == "fld") skipField = kind == Tag::Open && attribute(tag, "type") == "slidenum";
            else if (tables.on(name, tag, kind)) return;
            else if (name == "t") inText = kind == Tag::Open;
            else if ((name == "p" && kind == Tag::Close) || (name == "br" && kind != Tag::Close)) add(tables.text(), "\n");
        });
    tables.finish();
    return out;
}

std::string fromPowerPoint(Zip& zip, const std::string& main) {
    std::unordered_map<std::string, std::string> slides;
    for (auto& r : relations(zip, main))
        if (r.type == "slide") slides[r.id] = r.part;
    std::string out;
    walkXml(zip.read(main).value_or(""), [&](std::string_view name, std::string_view tag, Tag kind) {
        if (name != "sldid" || kind == Tag::Close) return;
        const auto found = slides.find(attribute(tag, ":id"));
        const std::string xml = found == slides.end() ? "" : zip.read(found->second).value_or("");
        bool shown = true;
        const size_t root = xml.find("sld ");
        if (root != std::string::npos) {
            const std::string show = attribute(std::string_view(xml).substr(root, xml.find('>', root) - root), "show");
            shown = show.empty() || isTrue(show);
        }
        if (shown && !xml.empty()) {
            add(out, shapesText(xml));
            for (auto& r : relations(zip, found->second)) {
                if (r.type == "diagramData") add(out, "\n" + shapesText(zip.read(r.part).value_or("")));
                if (r.type != "notesSlide") continue;
                const std::string notes = shapesText(zip.read(r.part).value_or(""));
                if (notes.find_first_not_of(" \n") != std::string::npos) add(out, "\n\nNotes: " + notes);
            }
        }
        add(out, "\f");  // also for a hidden one, so that the numbers stay right
    });
    return out;
}

// --- Excel -------------------------------------------------------------------------------

std::string plainNumber(double v) {
    std::array<char, 40> b;
    std::snprintf(b.data(), b.size(), std::fabs(v) < 1e16 && v == std::floor(v) ? "%.0f" : "%.15g", v);
    return b.data();
}

std::string formatDate(double v, bool year, bool month, bool day, bool time, bool since1904) {
    static constexpr const char* kMonths[] = {"January", "February", "March",     "April",   "May",      "June",
                                              "July",    "August",   "September", "October", "November", "December"};
    auto minutes = static_cast<int64_t>(std::llround((v - std::floor(v)) * 1440));
    int64_t days = static_cast<int64_t>(std::floor(v)) + minutes / 1440;
    minutes %= 1440;
    std::array<char, 24> b;
    std::string out;
    if (year || month || day) {
        days += since1904 ? 1462 : days < 60 ? 1 : 0;  // Excel counts a February 29, 1900
        // From days since December 30, 1899 to a date, after Howard Hinnant's civil_from_days.
        const int64_t z = days - 25569 + 719468, era = z / 146097, doe = z - era * 146097;
        const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const int64_t mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
        const std::string y = std::to_string(yoe + era * 400 + (m <= 2));
        if (day) out = std::string(kMonths[m - 1]) + " " + std::to_string(d) + ", " + y;
        else out = month ? std::string(kMonths[m - 1]) + " " + y : y;
    }
    if (time) {
        std::snprintf(b.data(), b.size(), "%02d:%02d", static_cast<int>(minutes / 60), static_cast<int>(minutes % 60));
        out += (out.empty() ? "" : " ") + std::string(b.data());
    }
    return out;
}

// A number as Excel shows it: its format says what is a date, a price or a share.
std::pair<std::string, Cell> formatNumber(double v, const std::string& code, bool since1904) {
    const auto plain = [&] { return std::pair{plainNumber(v), Cell::Number}; };
    // Sections for positive, negative and zero values.
    std::array<std::string, 3> sections;
    size_t n = 0;
    char quote = 0;
    for (size_t i = 0; i < code.size() && n < 3; ++i) {
        if (code[i] == '\\' && !quote && i + 1 < code.size()) sections[n] += code[i++];
        else if (code[i] == '"') quote = quote ? '\0' : '"';
        if (code[i] == ';' && !quote && (i == 0 || code[i - 1] != '\\')) ++n;
        else sections[n] += code[i];
    }
    const size_t used = v < 0 && n >= 1 ? 1 : v == 0 && n >= 2 ? 2 : 0;
    const std::string& f = sections[used];
    if (lower(f).find("general") != std::string::npos || f.find('@') != std::string::npos) return plain();

    std::string before, after;  // literal text around the digits
    size_t minWhole = 0, minPlaces = 0, places = 0;
    int percents = 0, thousands = 0;
    bool digits = false, point = false, group = false, commas = false;
    bool y = false, m = false, d = false, h = false, elapsed = false;
    for (size_t i = 0; i < f.size(); ++i) {
        const char c = f[i], low = static_cast<char>(c | 0x20);
        std::string& side = digits ? after : before;
        if (c == '"') {
            const size_t end = std::min(f.find('"', i + 1), f.size());
            side += f.substr(i + 1, end - i - 1);
            i = end;
        } else if (c == '\\') {
            if (i + 1 < f.size()) side += f[++i];
        } else if (c == '_' || c == '*') {
            ++i;
        } else if (c == '[') {
            const size_t end = std::min(f.find(']', i), f.size());
            const std::string inside = lower(f.substr(i + 1, end - i - 1));
            if (inside.starts_with('$')) side += f.substr(i + 2, std::min(f.find('-', i), end) - i - 2);
            else if (!inside.empty() && inside.find_first_not_of("hms") == std::string::npos) elapsed = h = true;
            i = end;
        } else if (c == '0' || c == '#' || c == '?') {
            digits = true;
            if (commas) group = true;
            if (point) minPlaces = c == '0' ? ++places : (++places, minPlaces);
            else minWhole += c == '0';
            commas = false;
            thousands = 0;
        } else if (c == ',' && digits) {
            commas = true;
            ++thousands;
        } else if (c == '.' && !(y || m || d || h)) {
            point = digits = true;
        } else if (c == '%') {
            ++percents;
            side += c;
        } else if (low == 'e' && digits) {
            return plain();
        } else if (c == '/' && digits) {
            return plain();
        } else if (low == 'y') {
            y = true;
        } else if (low == 'm') {
            m = true;
        } else if (low == 'd') {
            d = true;
        } else if (low == 'h' || low == 's') {
            h = true;
        } else if (low == 'a' && h) {
            break;  // AM/PM
        } else {
            side += c;
        }
    }
    if (y || m || d || h) {
        if (v < 0 || v > 2958465) return plain();
        if (elapsed) {
            std::array<char, 32> b;
            const auto minutes = static_cast<long long>(std::llround(v * 1440));
            std::snprintf(b.data(), b.size(), "%lld:%02lld", minutes / 60, minutes % 60);
            return {b.data(), Cell::Number};
        }
        if (h && !y && !d) m = false;  // minutes
        return {formatDate(v, y, m, d, h, since1904), Cell::Date};
    }
    if (!digits) {
        const std::string text = before + after;  // only words, such as "-" for nothing
        return text.find_first_not_of(' ') == std::string::npos ? plain() : std::pair{text, Cell::Number};
    }
    if (std::fabs(v) > 1e15) return plain();
    double shown = std::fabs(v) * (1 + 1e-15);  // 2.55 is stored as a little less, and shown as 2.6
    for (int i = 0; i < percents; ++i) shown *= 100;
    for (int i = 0; i < thousands; ++i) shown /= 1000;
    std::array<char, 400> b;
    places = std::min<size_t>(places, 15);
    std::snprintf(b.data(), b.size(), "%.*f", static_cast<int>(places), shown);
    std::string digitsText = b.data();
    const size_t dot = std::min(digitsText.find('.'), digitsText.size());
    if (places)
        while (digitsText.size() - dot - 1 > minPlaces && digitsText.back() == '0') digitsText.pop_back();
    if (digitsText.ends_with('.')) digitsText.pop_back();
    std::string whole = digitsText.substr(0, dot);
    if (whole == "0" && minWhole == 0) whole.clear();
    if (whole.size() < minWhole) whole.insert(0, std::min<size_t>(minWhole - whole.size(), 40), '0');
    if (group)
        for (size_t i = whole.size(); i > 3;) whole.insert(i -= 3, ",");
    std::string text = before + whole + (dot < digitsText.size() ? digitsText.substr(dot) : "") + after;
    if (v < 0 && used == 0) text.insert(0, "-");
    return {text, Cell::Number};
}

// Formats that files refer to by number only. Prices (5 to 8, 42 and 44) depend on the country of the computer, so they
// are left without a currency; Excel itself writes them out.
std::string builtInFormat(size_t id) {
    switch (id) {
        case 1: return "0";
        case 2: return "0.00";
        case 3: case 5: case 6: case 37: case 38: case 41: case 42: return "#,##0";
        case 4: case 7: case 8: case 39: case 40: case 43: case 44: return "#,##0.00";
        case 9: return "0%";
        case 10: return "0.00%";
        case 14: case 15: case 16: return "yyyy-mm-dd";
        case 17: return "mmm-yy";
        case 18: case 19: case 20: case 21: case 45: case 47: return "h:mm";
        case 22: return "yyyy-mm-dd h:mm";
        case 46: return "[h]:mm";
        default: return (id >= 27 && id <= 36) || (id >= 50 && id <= 58) ? "yyyy-mm-dd" : "";
    }
}

constexpr size_t kMaxColumn = 16384;

struct Workbook {
    std::vector<std::string> strings, formats;  // the format of each cell style
    bool since1904 = false;
};

std::string sheetText(std::string_view xml, const Workbook& book) {
    Table table;
    Row row;
    std::vector<bool> hiddenColumns(kMaxColumn + 1);
    size_t total = 0;
    std::string value, type;
    size_t number = 0, column = 0, style = 0;
    bool inValue = false, inPhonetic = false, hiddenRow = false;
    const auto finish = [&] {
        if (value.empty() || hiddenRow || type == "e") return;
        if (column > kMaxColumn) throw Error("the file is damaged");
        if (hiddenColumns[column]) return;
        Entry e{column, value, Cell::Text};
        if (type == "s") {
            const size_t i = toNumber(value, SIZE_MAX, SIZE_MAX);
            if (i >= book.strings.size()) return;
            e.text = book.strings[i];
        } else if (type == "b") {
            e.text = value == "1" ? "yes" : "no";
        } else if (type == "d") {
            e.kind = Cell::Date;
        } else if (type.empty() || type == "n") {
            char* end = nullptr;
            const double v = std::strtod(value.c_str(), &end);
            if (end == value.c_str() || !std::isfinite(v)) return;
            std::tie(e.text, e.kind) = formatNumber(v, style < book.formats.size() ? book.formats[style] : "", book.since1904);
            if (kindOf(e.text) == Cell::Date) e.kind = Cell::Date;
        }
        std::replace(e.text.begin(), e.text.end(), '\n', ' ');
        for (size_t at; (at = e.text.find("_x000D_")) != std::string::npos;) e.text.erase(at, 7);
        if ((total += e.text.size() + sizeof(Entry)) > kMaxText) throw Error("the file unpacks to more data than allowed");
        row.push_back(std::move(e));
    };
    walkXml(
        xml, [&](std::string_view s) { if (inValue && !inPhonetic) add(value, decodeEntities(s)); },
        [&](std::string_view name, std::string_view tag, Tag kind) {
            if (name == "col") {
                if (isTrue(attribute(tag, "hidden")))
                    for (size_t i = toNumber(attribute(tag, "min"), 1, kMaxColumn); i <= toNumber(attribute(tag, "max"), 1, kMaxColumn); ++i)
                        hiddenColumns[i] = true;
            } else if (name == "row") {
                if (kind == Tag::Close) table.row(std::exchange(row, {}), number);
                else {
                    number = toNumber(attribute(tag, "r"), number + 1, 1 << 24);
                    hiddenRow = isTrue(attribute(tag, "hidden"));
                    column = 0;
                }
            } else if (name == "c" && kind != Tag::Close) {
                size_t at = 0;
                for (char c : attribute(tag, "r")) at = c >= 'A' && c <= 'Z' && at < 20000 ? at * 26 + static_cast<size_t>(c - 'A' + 1) : at;
                column = at ? at : column + 1;
                type = attribute(tag, "t");
                style = toNumber(attribute(tag, "s"), 0, SIZE_MAX);
                value.clear();
            } else if (name == "c") finish();
            else if (name == "rph") inPhonetic = kind == Tag::Open;
            else if (name == "v" || name == "t") inValue = kind == Tag::Open;
        });
    return table.text();
}

std::string fromExcel(Zip& zip, const std::string& main) {
    Workbook book;
    std::unordered_map<std::string, std::string> sheets;
    for (auto& r : relations(zip, main)) {
        if (r.type == "worksheet") sheets[r.id] = r.part;
        if (r.type == "sharedStrings") {
            bool inText = false, inPhonetic = false;
            size_t total = 0;
            walkXml(
                zip.read(r.part).value_or(""),
                [&](std::string_view s) {
                    if (!inText || inPhonetic || book.strings.empty()) return;
                    if ((total += s.size()) > kMaxText) throw Error("the file unpacks to more data than allowed");
                    book.strings.back() += decodeEntities(s);
                },
                [&](std::string_view name, std::string_view, Tag kind) {
                    if (name == "si" && kind != Tag::Close) book.strings.emplace_back();
                    else if (name == "t") inText = kind == Tag::Open;
                    else if (name == "rph") inPhonetic = kind == Tag::Open;
                });
        }
        if (r.type == "styles") {
            std::unordered_map<size_t, std::string> own;
            bool inCells = false;
            walkXml(zip.read(r.part).value_or(""), [&](std::string_view name, std::string_view tag, Tag kind) {
                if (name == "numfmt" && kind != Tag::Close) own[toNumber(attribute(tag, "numFmtId"), 0, SIZE_MAX)] = attribute(tag, "formatCode");
                else if (name == "cellxfs") inCells = kind == Tag::Open;
                else if (name == "xf" && inCells && kind != Tag::Close) {
                    const size_t id = toNumber(attribute(tag, "numFmtId"), 0, SIZE_MAX);
                    const auto found = own.find(id);
                    book.formats.push_back(found == own.end() ? builtInFormat(id) : found->second);
                }
            });
        }
    }
    std::string out;
    walkXml(zip.read(main).value_or(""), [&](std::string_view name, std::string_view tag, Tag kind) {
        if (name == "workbookpr") book.since1904 = isTrue(attribute(tag, "date1904"));
        if (name != "sheet" || kind == Tag::Close) return;
        const std::string state = attribute(tag, "state");
        const auto found = sheets.find(attribute(tag, ":id"));
        if (found == sheets.end() || state == "hidden" || state == "veryHidden") return;
        std::string text = sheetText(zip.read(found->second).value_or(""), book);
        for (auto& r : relations(zip, found->second))
            if (r.type == "drawing") add(text, "\n" + shapesText(zip.read(r.part).value_or("")));
        if (text.find_first_not_of(" \n") == std::string::npos) return;
        add(out, attribute(tag, "name") + "\n\n" + text + "\f");  // the first line of a sheet is its name
    });
    return out;
}

struct Kind {
    std::string_view extension, main;
    const char* name;
    std::string (*read)(Zip&, const std::string&);
};
constexpr Kind kKinds[] = {{".docx", "word/document.xml", "Word document", fromWord},
                           {".pptx", "ppt/presentation.xml", "PowerPoint file", fromPowerPoint},
                           {".xlsx", "xl/workbook.xml", "Excel file", fromExcel}};

const Kind* kindFor(std::string_view extension) {
    for (auto& k : kKinds)
        if (extension == k.extension || (extension.size() == 5 && extension.ends_with('m') && extension.substr(0, 4) == k.extension.substr(0, 4)))
            return &k;
    return nullptr;
}

}  // namespace

bool isOffice(std::string_view extension) { return kindFor(extension) != nullptr; }

Extracted fromOffice(std::span<const uint8_t> file, std::string_view extension) {
    const Kind& kind = *kindFor(extension);
    Zip zip(file, kind.name);
    std::string main(kind.main);  // nearly always; the list of relations tells it for certain
    for (auto& r : relations(zip, ""))
        if (r.type == "officeDocument") main = r.part;
    if (!zip.read(main)) throw Error(std::string("this is not a ") + kind.name);
    return {"", kind.read(zip, main)};
}

std::string fromCsv(std::string_view s) {
    // Between the values is whatever sign the first line has most of. Excel uses the semicolon in much of Europe.
    if (s.starts_with("sep=")) s.remove_prefix(std::min(s.find('\n'), s.size() - 1) + 1);
    std::array<size_t, 4> counts{};
    static constexpr std::string_view kSigns = ",;\t|";
    bool quoted = false;
    for (char c : s) {
        if (c == '"') quoted = !quoted;
        else if (c == '\n' && !quoted) break;
        else if (const size_t k = kSigns.find(c); k != std::string_view::npos && !quoted) ++counts[k];
    }
    const char sign = kSigns[static_cast<size_t>(std::max_element(counts.begin(), counts.end()) - counts.begin())];
    Table table;
    Row row;
    std::string value;
    size_t number = 0, column = 0;
    quoted = false;
    const auto endValue = [&] {
        const Cell kind = kindOf(value);
        row.push_back({column++, std::exchange(value, {}), kind});
    };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '"') {
            if (quoted && i + 1 < s.size() && s[i + 1] == '"') value += s[i++];
            else if (quoted || value.empty()) quoted = !quoted;
            else value += '"';
        } else if (s[i] == sign && !quoted) {
            endValue();
        } else if (s[i] == '\n' && !quoted) {
            endValue();
            table.row(std::exchange(row, {}), ++number);
            column = 0;
        } else if (s[i] != '\r') {
            value += s[i] == '\n' ? ' ' : s[i];
        }
    }
    endValue();
    table.row(std::move(row), ++number);
    return table.text();
}

}  // namespace vs
