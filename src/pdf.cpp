// Reads the text of a PDF: objects, compressed streams, fonts and the page descriptions.
//
// The table of object positions at the end of a PDF is often wrong, so it is not used: the file
// is read from front to back, and the last definition of each object counts.
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

#include "extract.hpp"
#include "text.hpp"

namespace vs {
namespace {

#include "pdf_tables.inc"

constexpr int kMaxDepth = 60;
constexpr size_t kMaxText = 64 << 20;
constexpr size_t kMaxOperations = 20'000'000;
// A tiny file can describe a huge one, by compression or by naming the same part many times. So
// everything that is unpacked or kept is counted, however often it was seen before.
constexpr size_t kMaxKept = 6'000'000;     // values and table entries of the whole file
constexpr size_t kMaxSkipped = 50'000'000;  // values that are read but not kept
constexpr size_t kMaxAtOnce = 1'000'000;  // values between two operators of a page

struct TooComplex : Error {
    TooComplex() : Error("the PDF is too complex") {}
};

struct Value;
using Array = std::vector<Value>;
using Dict = std::map<std::string, Value, std::less<>>;

struct Value {
    enum class Kind { None, Number, String, Name, List, Map, Reference, Word } kind = Kind::None;
    double number = 0;  // also the object number of a reference
    std::string text;   // of strings, names and words
    std::shared_ptr<const Array> array;
    std::shared_ptr<const Dict> dict;

    bool is(Kind k) const { return kind == k; }
    bool isWord(std::string_view w) const { return kind == Kind::Word && text == w; }
    bool isName(std::string_view n) const { return kind == Kind::Name && text == n; }
};
using Kind = Value::Kind;

bool isBlank(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\0'; }
bool isDelimiter(char c) { return std::string_view("()<>[]{}/%").find(c) != std::string_view::npos; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }
int hexDigit(char c) {
    if (isDigit(c)) return c - '0';
    const int l = c | 0x20;
    return l >= 'a' && l <= 'f' ? l - 'a' + 10 : -1;
}

class Lexer {
public:
    // Values are counted against `kept` if given, else against a limit that `restart` renews.
    Lexer(std::string_view s, size_t at = 0, size_t* kept = nullptr) : s_(s), at_(at), kept_(kept) {}
    // Returns the number of values since the last call.
    size_t restart() { return std::exchange(count_, 0); }
    size_t at() const { return at_; }
    void seek(size_t at) { at_ = std::min(at, s_.size()); }
    bool done() {
        skipBlanks();
        return at_ >= s_.size();
    }

    // The next value; with `references`, "12 0 R" is one.
    Value next(bool references, int depth = 0) {
        skipBlanks();
        Value v;
        if (at_ >= s_.size()) return v;
        if (++(kept_ ? *kept_ : count_) > (kept_ ? kMaxKept : kMaxAtOnce)) throw TooComplex();
        if (depth > kMaxDepth) throw Error("the file is nested too deeply");
        const char c = s_[at_];
        if (c == '/') {
            v.kind = Kind::Name;
            for (++at_; at_ < s_.size() && !isBlank(s_[at_]) && !isDelimiter(s_[at_]); ++at_) {
                if (s_[at_] == '#' && at_ + 2 < s_.size() && hexDigit(s_[at_ + 1]) >= 0 && hexDigit(s_[at_ + 2]) >= 0) {
                    v.text += static_cast<char>(hexDigit(s_[at_ + 1]) * 16 + hexDigit(s_[at_ + 2]));
                    at_ += 2;
                } else {
                    v.text += s_[at_];
                }
            }
        } else if (c == '(') {
            literal(v);
        } else if (c == '<' && at_ + 1 < s_.size() && s_[at_ + 1] == '<') {
            at_ += 2;
            Dict d;
            while (!done() && s_[at_] != '>') {
                Value key = next(references, depth + 1);
                if (!key.is(Kind::Name)) continue;
                if (done() || s_[at_] == '>') break;
                d[std::move(key.text)] = next(references, depth + 1);
            }
            at_ = std::min(at_ + 2, s_.size());
            v.kind = Kind::Map;
            v.dict = std::make_shared<const Dict>(std::move(d));
        } else if (c == '<') {
            v.kind = Kind::String;
            int high = -1;
            for (++at_; at_ < s_.size() && s_[at_] != '>'; ++at_) {
                const int d = hexDigit(s_[at_]);
                if (d < 0) continue;
                if (high < 0) {
                    high = d;
                } else {
                    v.text += static_cast<char>(high * 16 + d);
                    high = -1;
                }
            }
            if (high >= 0) v.text += static_cast<char>(high * 16);
            if (at_ < s_.size()) ++at_;
        } else if (c == '[') {
            ++at_;
            Array a;
            while (!done() && s_[at_] != ']') a.push_back(next(references, depth + 1));
            if (at_ < s_.size()) ++at_;
            v.kind = Kind::List;
            v.array = std::make_shared<const Array>(std::move(a));
        } else if (isDigit(c) || c == '-' || c == '+' || c == '.') {
            v.kind = Kind::Number;
            v.number = number();
            if (references && isDigit(c)) {
                const size_t back = at_;
                skipBlanks();
                if (at_ < s_.size() && isDigit(s_[at_])) {
                    number();
                    skipBlanks();
                    if (at_ < s_.size() && s_[at_] == 'R' && (at_ + 1 == s_.size() || isBlank(s_[at_ + 1]) || isDelimiter(s_[at_ + 1]))) {
                        ++at_;
                        v.kind = Kind::Reference;
                        return v;
                    }
                }
                at_ = back;
            }
        } else if (isDelimiter(c)) {
            ++at_;  // a stray bracket
            v.kind = Kind::Word;
        } else {
            v.kind = Kind::Word;
            while (at_ < s_.size() && !isBlank(s_[at_]) && !isDelimiter(s_[at_])) v.text += s_[at_++];
        }
        return v;
    }

private:
    void skipBlanks() {
        for (; at_ < s_.size(); ++at_) {
            if (s_[at_] == '%') {
                while (at_ < s_.size() && s_[at_] != '\n' && s_[at_] != '\r') ++at_;
                if (at_ >= s_.size()) return;
            } else if (!isBlank(s_[at_])) {
                return;
            }
        }
    }
    double number() {
        double sign = 1, v = 0, unit = 1;
        bool fraction = false;
        for (; at_ < s_.size(); ++at_) {
            const char c = s_[at_];
            if (c == '-') sign = -1;
            else if (c == '.') fraction = true;
            else if (isDigit(c)) {
                if (fraction) unit /= 10;
                v = fraction ? v + (c - '0') * unit : std::min(v * 10 + (c - '0'), 1e15);
            } else if (c != '+') break;
        }
        return sign * v;
    }
    void literal(Value& v) {
        v.kind = Kind::String;
        int open = 1;
        for (++at_; at_ < s_.size(); ++at_) {
            char c = s_[at_];
            if (c == '(') ++open;
            if (c == ')' && --open == 0) {
                ++at_;
                return;
            }
            if (c != '\\') {
                v.text += c;
                continue;
            }
            if (++at_ >= s_.size()) return;
            c = s_[at_];
            static constexpr std::string_view kFrom = "nrtbf", kTo = "\n\r\t\b\f";
            if (const size_t k = kFrom.find(c); k != std::string_view::npos) {
                v.text += kTo[k];
            } else if (c >= '0' && c <= '7') {
                int code = 0;
                for (int i = 0; i < 3 && at_ < s_.size() && s_[at_] >= '0' && s_[at_] <= '7'; ++i) code = code * 8 + (s_[at_++] - '0');
                --at_;
                v.text += static_cast<char>(code);
            } else if (c == '\r') {
                if (at_ + 1 < s_.size() && s_[at_ + 1] == '\n') ++at_;
            } else if (c != '\n') {
                v.text += c;
            }
        }
    }

    std::string_view s_;
    size_t at_;
    size_t* kept_;
    size_t count_ = 0;
};

struct Object {
    Value value;
    std::string_view stream;  // still encoded
    size_t position = 0;      // later definitions replace earlier ones
};

class File {
public:
    explicit File(std::string_view data) : data_(data) {
        if (data.substr(0, 1024).find("%PDF-") == std::string_view::npos) throw Error("this is not a PDF file");
        scan();
        openObjectStreams();
    }

    const Value& resolve(const Value& v) const {
        const Value* p = &v;
        for (int i = 0; i < 20 && p->is(Kind::Reference); ++i) {
            const Object* o = object(*p);
            if (!o) return kNone;
            p = &o->value;
        }
        return p->is(Kind::Reference) ? kNone : *p;
    }
    const Object* object(const Value& reference) const {
        if (!reference.is(Kind::Reference)) return nullptr;
        const auto it = objects_.find(static_cast<int64_t>(reference.number));
        return it == objects_.end() ? nullptr : &it->second;
    }
    const Value& get(const Value& dict, std::string_view key) const { return resolve(raw(dict, key)); }
    static const Value& raw(const Value& dict, std::string_view key) {
        if (!dict.is(Kind::Map)) return kNone;
        const auto it = dict.dict->find(key);
        return it == dict.dict->end() ? kNone : it->second;
    }
    const Value& root() const { return resolve(root_); }

    // Counts table entries made from the file.
    void keep(size_t entries) const {
        if ((kept_ += entries) > kMaxKept) throw TooComplex();
    }

    std::string decode(const Object& o) const {
        std::string data;
        const auto count = [&](size_t bytes) {
            if (bytes > kMaxUnpacked - unpacked_) throw Error("the file unpacks to more data than allowed");
            unpacked_ += bytes;
        };
        count(o.stream.size());
        data = o.stream;
        const Value& filters = get(o.value, "Filter");
        std::vector<std::string> names;
        if (filters.is(Kind::Name)) names.push_back(filters.text);
        if (filters.is(Kind::List))
            for (auto& f : *filters.array) names.push_back(resolve(f).text);
        for (auto& n : names) {
            if (n == "FlateDecode" || n == "Fl") {
                const std::span in(reinterpret_cast<const uint8_t*>(data.data()), data.size());
                if (in.size() < 2) return {};
                const Bytes out = inflate(in.subspan(2), kMaxUnpacked - unpacked_, true);
                count(out.size());
                data.assign(out.begin(), out.end());
            } else if (n == "ASCIIHexDecode" || n == "AHx") {
                data = Lexer("<" + data).next(false).text;
            } else if (n == "ASCII85Decode" || n == "A85") {
                data = ascii85(data);
            } else {
                return {};  // pictures, and rare old formats
            }
        }
        return data;
    }

private:
    static inline const Value kNone{};

    static std::string ascii85(const std::string& in) {
        std::string out;
        uint32_t v = 0;
        int n = 0;
        for (char c : in) {
            if (c == '~') break;
            if (c == 'z' && n == 0) out.append(4, '\0');
            if (c < '!' || c > 'u') continue;
            v = v * 85 + static_cast<uint32_t>(c - '!');
            if (++n < 5) continue;
            for (int s = 24; s >= 0; s -= 8) out += static_cast<char>(v >> s);
            v = 0;
            n = 0;
        }
        if (n > 1) {
            for (int i = n; i < 5; ++i) v = v * 85 + 84;
            for (int i = 0; i < n - 1; ++i) out += static_cast<char>(v >> (24 - 8 * i));
        }
        return out;
    }

    void noteTrailer(const Value& v) {
        if (!raw(v, "Encrypt").is(Kind::None)) throw Error("the PDF is protected with a password or usage rights");
        if (raw(v, "Root").is(Kind::Reference)) root_ = raw(v, "Root");
    }

    void scan() {
        for (size_t at = 0; at < data_.size();) {
            const size_t word = data_.find_first_of("ot", at);
            if (word == std::string_view::npos) break;
            at = word + 1;
            const auto rest = data_.substr(word);
            if (rest.starts_with("trailer")) {
                Lexer lex(data_, word + 7, &kept_);
                noteTrailer(tryNext(lex));
                at = std::max(at, lex.at());
                continue;
            }
            if (!rest.starts_with("obj")) continue;
            const auto id = numberBefore(word);
            if (!id) continue;
            Lexer lex(data_, word + 3, &kept_);
            Object o;
            const size_t before = kept_;
            o.value = tryNext(lex);
            o.position = word;
            at = std::max(at, lex.at());
            if (skip(o.value, before)) continue;
            if (o.value.is(Kind::Map) && !lex.done() && data_.substr(lex.at()).starts_with("stream")) {
                size_t begin = lex.at() + 6;
                if (begin < data_.size() && data_[begin] == '\r') ++begin;
                if (begin < data_.size() && data_[begin] == '\n') ++begin;
                // The stated length is right in nearly every file. Checked, because it need not be.
                const Value& length = raw(o.value, "Length");
                size_t end = std::string_view::npos;
                if (length.is(Kind::Number) && length.number >= 0 && length.number <= static_cast<double>(data_.size() - begin)) {
                    const size_t stated = begin + static_cast<size_t>(length.number);
                    const size_t mark = data_.substr(stated, 20).find("endstream");
                    if (mark != std::string_view::npos) end = stated;
                }
                if (end == std::string_view::npos) end = std::min(data_.find("endstream", begin), data_.size());
                o.stream = data_.substr(begin, end - begin);
                at = end;
                if (raw(o.value, "Type").isName("XRef")) noteTrailer(o.value);
            }
            if (raw(o.value, "Type").isName("Catalog") && root_.is(Kind::None)) {
                root_.kind = Kind::Reference;
                root_.number = static_cast<double>(*id);
            }
            objects_[*id] = std::move(o);
        }
    }

    // The structure for screen readers can be most of a file and is not needed. `before` is what
    // kept_ was before this value was read.
    bool skip(const Value& v, size_t before) {
        if (!raw(v, "Type").isName("StructElem")) return false;
        if ((skipped_ += kept_ - before) > kMaxSkipped) throw TooComplex();
        kept_ = before;
        return true;
    }

    static Value tryNext(Lexer& lex) {
        try {
            return lex.next(true);
        } catch (const TooComplex&) {
            throw;
        } catch (const Error&) {
            return {};
        }
    }

    // Reads "12 0 " backwards.
    std::optional<int64_t> numberBefore(size_t at) const {
        const auto blanks = [&] {
            const size_t start = at;
            while (at > 0 && isBlank(data_[at - 1])) --at;
            return at < start;
        };
        const auto digits = [&] {
            const size_t end = at;
            while (at > 0 && isDigit(data_[at - 1]) && end - at < 10) --at;
            return data_.substr(at, end - at);
        };
        blanks();
        if (digits().empty() || !blanks()) return std::nullopt;
        const auto id = digits();
        if (id.empty()) return std::nullopt;
        return std::stoll(std::string(id));
    }

    void openObjectStreams() {
        std::vector<const Object*> streams;
        for (auto& [id, o] : objects_)
            if (raw(o.value, "Type").isName("ObjStm")) streams.push_back(&o);
        std::sort(streams.begin(), streams.end(), [](auto* a, auto* b) { return a->position < b->position; });
        std::vector<std::pair<int64_t, Object>> found;
        for (const Object* s : streams) {
            const std::string text = decode(*s);
            const Value &n = get(s->value, "N"), &first = get(s->value, "First");
            if (!n.is(Kind::Number) || !first.is(Kind::Number)) continue;
            Lexer heads(text);
            for (double i = 0; i < n.number && !heads.done(); ++i) {
                heads.restart();
                const Value id = heads.next(false), offset = heads.next(false);
                if (!id.is(Kind::Number) || !offset.is(Kind::Number) || offset.number < 0) break;
                const double at = first.number + offset.number;
                if (at < 0 || at >= static_cast<double>(text.size())) continue;
                Lexer lex(text, static_cast<size_t>(at), &kept_);
                Object o;
                const size_t before = kept_;
                o.value = tryNext(lex);
                if (skip(o.value, before)) continue;
                o.position = s->position;
                found.emplace_back(static_cast<int64_t>(id.number), std::move(o));
            }
        }
        for (auto& [id, o] : found) {
            const auto it = objects_.find(id);
            if (it != objects_.end() && it->second.position > o.position) continue;
            if (root_.is(Kind::None) && raw(o.value, "Type").isName("Catalog")) {
                root_.kind = Kind::Reference;
                root_.number = static_cast<double>(id);
            }
            objects_[id] = std::move(o);
        }
    }

    std::string_view data_;
    std::unordered_map<int64_t, Object> objects_;
    Value root_;
    mutable size_t unpacked_ = 0, kept_ = 0;
    size_t skipped_ = 0;
};

// --- Fonts -------------------------------------------------------------------------------

std::u32string fromUtf16(std::string_view s) {
    std::u32string out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        auto c = static_cast<char32_t>((static_cast<uint8_t>(s[i]) << 8) | static_cast<uint8_t>(s[i + 1]));
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < s.size()) {
            const auto low = static_cast<char32_t>((static_cast<uint8_t>(s[i + 2]) << 8) | static_cast<uint8_t>(s[i + 3]));
            if (low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
        }
        if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
        out += c;
    }
    return out;
}

std::u32string glyphText(std::string_view name) {
    if (const size_t dot = name.find('.'); dot != std::string_view::npos && dot > 0) name = name.substr(0, dot);
    const auto it = std::lower_bound(std::begin(kGlyphNames), std::end(kGlyphNames), name,
                                     [](const GlyphName& g, std::string_view n) { return std::string_view(g.name) < n; });
    if (it != std::end(kGlyphNames) && it->name == name) return {it->code};
    const auto hex = [](std::string_view s) -> char32_t {
        char32_t v = 0;
        for (char c : s) {
            if (hexDigit(c) < 0) return 0;
            v = v * 16 + static_cast<char32_t>(hexDigit(c));
        }
        return v <= 0x10FFFF && !(v >= 0xD800 && v < 0xE000) ? v : 0;
    };
    char32_t c = 0;
    if (name.starts_with("uni") && name.size() >= 7) c = hex(name.substr(3, 4));
    else if (name.starts_with("u") && name.size() >= 5 && name.size() <= 7) c = hex(name.substr(1));
    return c ? std::u32string{c} : std::u32string{};
}

struct Glyph {
    std::u32string text;  // empty if unknown
    double width = 0.5;   // in units of the font size
};

class Font {
public:
    Font(const File& f, const Value& dict) {
        composite_ = f.get(dict, "Subtype").isName("Type0");
        if (composite_) step_ = 2;
        if (const Object* map = f.object(File::raw(dict, "ToUnicode"))) readMap(f, f.decode(*map));
        if (composite_) {
            // Nearly always "Identity-H": two bytes per character. A map in the file may say one.
            if (const Object* map = f.object(File::raw(dict, "Encoding"))) {
                const std::string cmap = f.decode(*map);
                Lexer lex(cmap);
                while (!lex.done() && !lex.next(false).isWord("begincodespacerange")) {}
                step_ = std::clamp<size_t>(lex.next(false).text.size(), 1, 2);
            }
            const Value& parts = f.get(dict, "DescendantFonts");
            if (parts.is(Kind::List) && !parts.array->empty()) readWideWidths(f, f.resolve(parts.array->front()));
        } else {
            readSimple(f, dict);
        }
    }

    // Calls back with each character of a string; `space` marks single-byte blanks, which word spacing widens.
    template <class F>
    void each(const std::string& s, const F& f) const {
        for (size_t i = 0; i + step_ <= s.size(); i += step_) {
            uint32_t code = static_cast<uint8_t>(s[i]);
            if (step_ == 2) code = code << 8 | static_cast<uint8_t>(s[i + 1]);
            Glyph g;
            if (const auto w = widths_.find(code); w != widths_.end()) g.width = w->second;
            else g.width = defaultWidth_;
            if (const auto u = unicode_.find(code); u != unicode_.end()) g.text = u->second;
            else if (!composite_) g.text = simple_[code];
            f(g, !composite_ && code == 32);
        }
    }

private:
    void readMap(const File& f, const std::string& cmap) {
        const auto code = [](const std::string& s) {
            uint32_t v = 0;
            for (char c : s) v = v << 8 | static_cast<uint8_t>(c);
            return v;
        };
        Lexer lex(cmap);
        std::vector<Value> args;
        size_t total = 0;
        while (!lex.done()) {
            Value v = lex.next(false);
            if (!v.is(Kind::Word)) {
                args.push_back(std::move(v));
                continue;
            }
            lex.restart();
            if (v.text == "endbfchar") {
                f.keep(args.size() / 2);
                for (size_t i = 0; i + 1 < args.size(); i += 2) unicode_[code(args[i].text)] = fromUtf16(args[i + 1].text);
            } else if (v.text == "endbfrange") {
                for (size_t i = 0; i + 2 < args.size(); i += 3) {
                    const uint32_t from = code(args[i].text), to = code(args[i + 1].text);
                    if (to < from || to - from > 0xFFFF || (total += to - from + 1) > 1'000'000) continue;
                    f.keep(to - from + 1);
                    const Value& target = args[i + 2];
                    std::u32string text = fromUtf16(target.text);
                    for (uint32_t c = from; c <= to; ++c) {
                        if (target.is(Kind::List)) {
                            if (c - from >= target.array->size()) break;
                            unicode_[c] = fromUtf16((*target.array)[c - from].text);
                        } else if (!text.empty()) {
                            unicode_[c] = text;
                            ++text.back();
                        }
                    }
                }
            }
            args.clear();
        }
    }

    void readSimple(const File& f, const Value& dict) {
        const Value &encoding = f.get(dict, "Encoding"), &descriptor = f.get(dict, "FontDescriptor");
        const Value& base = encoding.is(Kind::Name) ? encoding : f.get(encoding, "BaseEncoding");
        const char16_t* table = base.isName("WinAnsiEncoding") ? kWinAnsi : base.isName("MacRomanEncoding") ? kMacRoman : kStandard;
        for (size_t i = 0; i < 256; ++i)
            if (table[i]) simple_[i] = {table[i]};
        if (base.is(Kind::None))
            if (const Object* program = f.object(File::raw(descriptor, "FontFile"))) readBuiltIn(f.decode(*program));
        const bool drawn = f.get(dict, "Subtype").isName("Type3");
        const Value& differences = f.get(encoding, "Differences");
        if (differences.is(Kind::List)) {
            size_t at = 0;
            for (const Value& item : *differences.array) {
                const Value& v = f.resolve(item);
                if (v.is(Kind::Number)) at = v.number >= 0 && v.number < 256 ? static_cast<size_t>(v.number) : 256;
                else if (at < 256) {
                    simple_[at] = glyphText(v.text);
                    // Converters of old TeX files name drawn letters after their code: /a65 is "A".
                    if (drawn && at >= 32 && at < 127 && simple_[at].empty() && v.text.size() > 1 && v.text.substr(1) == std::to_string(at))
                        simple_[at] = {static_cast<char32_t>(at)};
                    ++at;
                }
            }
        }
        double unit = 0.001;
        const Value& matrix = f.get(dict, "FontMatrix");
        if (matrix.is(Kind::List) && !matrix.array->empty()) unit = std::abs(f.resolve(matrix.array->front()).number);
        if (const Value& missing = f.get(descriptor, "MissingWidth"); missing.number > 0) defaultWidth_ = missing.number * unit;
        const Value &first = f.get(dict, "FirstChar"), &widths = f.get(dict, "Widths");
        if (widths.is(Kind::List))
            for (size_t i = 0; i < widths.array->size() && i < 256; ++i)
                widths_[static_cast<uint32_t>(std::clamp(first.number, 0.0, 255.0)) + static_cast<uint32_t>(i)] =
                    f.resolve((*widths.array)[i]).number * unit;
    }

    // An embedded Type 1 font starts with readable lines such as "dup 65 /A put".
    void readBuiltIn(const std::string& program) {
        const size_t begin = program.find("/Encoding"), end = program.find("eexec");
        if (begin == std::string::npos || program.compare(begin + 9, 17, " StandardEncoding") == 0) return;
        Lexer lex(std::string_view(program).substr(0, end), begin + 9);
        while (!lex.done()) {
            lex.restart();
            const Value v = lex.next(false);
            if (v.isWord("def") || v.isWord("readonly")) break;
            if (!v.isWord("dup")) continue;
            const Value code = lex.next(false), name = lex.next(false);
            if (code.is(Kind::Number) && name.is(Kind::Name) && code.number >= 0 && code.number < 256)
                simple_[static_cast<size_t>(code.number)] = glyphText(name.text);
        }
    }

    void readWideWidths(const File& f, const Value& part) {
        const Value& standard = f.get(part, "DW");
        defaultWidth_ = standard.is(Kind::Number) ? standard.number / 1000 : 1;
        const Value& w = f.get(part, "W");
        if (!w.is(Kind::List)) return;
        const Array& a = *w.array;
        size_t total = 0;
        for (size_t i = 0; i + 1 < a.size();) {
            const double first = f.resolve(a[i]).number;
            const Value& second = f.resolve(a[i + 1]);
            if (first < 0 || first > 0xFFFF) return;
            if (second.is(Kind::List)) {
                f.keep(std::min<size_t>(second.array->size(), 0x10000));
                for (size_t k = 0; k < second.array->size() && k <= 0xFFFF; ++k)
                    widths_[static_cast<uint32_t>(first) + static_cast<uint32_t>(k)] = f.resolve((*second.array)[k]).number / 1000;
                i += 2;
            } else {
                if (i + 2 >= a.size() || second.number > 0xFFFF) return;
                const double width = f.resolve(a[i + 2]).number / 1000;
                if (second.number >= first) f.keep(static_cast<size_t>(second.number - first) + 1);
                for (auto c = static_cast<uint32_t>(first); c <= static_cast<uint32_t>(std::max(0.0, second.number)); ++c) {
                    if (++total > 1'000'000) return;
                    widths_[c] = width;
                }
                i += 3;
            }
        }
    }

    bool composite_ = false;
    size_t step_ = 1;  // bytes per character
    std::unordered_map<uint32_t, std::u32string> unicode_;
    std::unordered_map<uint32_t, double> widths_;
    double defaultWidth_ = 0.5;
    std::array<std::u32string, 256> simple_;
};

// --- Pages -------------------------------------------------------------------------------

struct Matrix {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    Matrix operator*(const Matrix& o) const {  // first this, then o
        return {a * o.a + b * o.c, a * o.b + b * o.d, c * o.a + d * o.c, c * o.b + d * o.d, e * o.a + f * o.c + o.e, e * o.b + f * o.d + o.f};
    }
};

class Reader {
public:
    explicit Reader(const File& f) : file_(f) {}

    std::string read() {
        std::set<double> seen;
        pages(File::raw(file_.root(), "Pages"), {}, seen, 0);
        if (known_ + unknown_ == 0) throw Error("the PDF contains no text; it may be a scan, which needs text recognition first");
        if (unknown_ > known_) throw Error("the letters in this PDF cannot be decoded, because it does not say what its font's symbols mean");
        return std::move(out_);
    }

private:
    void pages(const Value& node, const Value& inherited, std::set<double>& seen, int depth) {
        if (depth > kMaxDepth || (node.is(Kind::Reference) && !seen.insert(node.number).second)) return;
        const Value& page = file_.resolve(node);
        const Value& own = file_.get(page, "Resources");
        const Value resources = own.is(Kind::Map) ? own : inherited;
        const Value& kids = file_.get(page, "Kids");
        if (kids.is(Kind::List)) {
            for (auto& k : *kids.array) pages(k, resources, seen, depth + 1);
            return;
        }
        std::string content;
        const auto add = [&](const Value& v) {
            if (const Object* o = file_.object(v)) content += file_.decode(*o) + "\n";
        };
        const Value& raw = File::raw(page, "Contents");
        const Value& contents = file_.resolve(raw);
        if (contents.is(Kind::List))
            for (auto& c : *contents.array) add(c);
        else add(raw);
        hasLast_ = false;
        run(content, resources, {}, 0);
        fields(page, resources);
        out_ += "\n\f\n";  // a form feed ends each page, also one without text
    }

    struct State {
        Matrix page;
        std::shared_ptr<const Font> font;
        double size = 1, charSpace = 0, wordSpace = 0, scale = 1, leading = 0, rise = 0;
    };

    std::shared_ptr<const Font> font(const Value& resources, const std::string& name) {
        const Value& fonts = file_.get(resources, "Font");
        const Value& entry = File::raw(fonts, name);
        if (entry.is(Kind::Reference)) {
            auto& known = fonts_[entry.number];
            if (!known) known = std::make_shared<const Font>(file_, file_.resolve(entry));
            return known;
        }
        return entry.is(Kind::Map) ? std::make_shared<const Font>(file_, entry) : nullptr;
    }

    void run(const std::string& content, const Value& resources, const Matrix& start, int depth) {
        Lexer lex(content);
        std::vector<Value> args;
        State s;
        s.page = start;
        std::vector<State> stack;
        Matrix text, line;
        const auto num = [&](size_t i) { return i < args.size() ? args[i].number : 0.0; };
        const auto nextLine = [&](double x, double y) { text = line = Matrix{1, 0, 0, 1, x, y} * line; };
        while (!lex.done()) {
            Value v = lex.next(false);
            if ((operations_ += lex.restart()) > kMaxOperations) throw TooComplex();
            if (!v.is(Kind::Word)) {
                if (args.size() < 64) args.push_back(std::move(v));
                continue;
            }
            const std::string& op = v.text;
            if (op == "BT") {
                text = line = {};
            } else if (op == "Tf" && args.size() >= 2) {
                s.font = font(resources, args[0].text);
                s.size = num(1);
            } else if (op == "Tc") {
                s.charSpace = num(0);
            } else if (op == "Tw") {
                s.wordSpace = num(0);
            } else if (op == "Tz") {
                s.scale = num(0) / 100;
            } else if (op == "TL") {
                s.leading = num(0);
            } else if (op == "Ts") {
                s.rise = num(0);
            } else if (op == "Td") {
                nextLine(num(0), num(1));
            } else if (op == "TD") {
                s.leading = -num(1);
                nextLine(num(0), num(1));
            } else if (op == "T*") {
                nextLine(0, -s.leading);
            } else if (op == "Tm") {
                text = line = {num(0), num(1), num(2), num(3), num(4), num(5)};
            } else if (op == "Tj" && !args.empty()) {
                show(s, text, args[0].text);
            } else if (op == "'" && !args.empty()) {
                nextLine(0, -s.leading);
                show(s, text, args[0].text);
            } else if (op == "\"" && args.size() >= 3) {
                s.wordSpace = num(0);
                s.charSpace = num(1);
                nextLine(0, -s.leading);
                show(s, text, args[2].text);
            } else if (op == "TJ" && !args.empty() && args[0].is(Kind::List)) {
                for (const Value& part : *args[0].array) {
                    if (part.is(Kind::String)) show(s, text, part.text);
                    else text = Matrix{1, 0, 0, 1, -part.number / 1000 * s.size * s.scale, 0} * text;
                }
            } else if (op == "cm") {
                s.page = Matrix{num(0), num(1), num(2), num(3), num(4), num(5)} * s.page;
            } else if (op == "q") {
                if (stack.size() < 1000) stack.push_back(s);
            } else if (op == "Q") {
                if (!stack.empty()) {
                    s = stack.back();
                    stack.pop_back();
                }
            } else if (op == "Do" && !args.empty() && depth < 8) {
                const Object* part = file_.object(File::raw(file_.get(resources, "XObject"), args[0].text));
                if (part && file_.get(part->value, "Subtype").isName("Form")) form(*part, resources, s.page, depth + 1);
            } else if (op == "ID") {  // a picture within the page description
                size_t end = lex.at();
                do {
                    end = content.find("EI", end + 1);
                } while (end != std::string::npos && !(isBlank(content[end - 1]) && (end + 2 >= content.size() || isBlank(content[end + 2]))));
                lex.seek(end == std::string::npos ? content.size() : end + 2);
            }
            args.clear();
        }
    }

    // A page description within another one.
    void form(const Object& part, const Value& resources, const Matrix& place, int depth) {
        Matrix m;
        const Value& stated = file_.get(part.value, "Matrix");
        if (stated.is(Kind::List) && stated.array->size() == 6) {
            const Array& n = *stated.array;
            m = {n[0].number, n[1].number, n[2].number, n[3].number, n[4].number, n[5].number};
        }
        const Value& own = file_.get(part.value, "Resources");
        run(file_.decode(part), own.is(Kind::Map) ? own : resources, m * place, depth);
    }

    // What someone typed into a form is not part of the page itself.
    void fields(const Value& page, const Value& resources) {
        const Value& all = file_.get(page, "Annots");
        if (!all.is(Kind::List)) return;
        for (auto& a : *all.array) {
            const Value& field = file_.resolve(a);
            const Value& type = file_.get(field, "Subtype");
            if (!type.isName("Widget") && !type.isName("FreeText")) continue;
            const Value& looks = file_.get(field, "AP");
            const Object* look = file_.object(File::raw(looks, "N"));
            if (!look) continue;
            hasLast_ = false;
            out_ += '\n';
            form(*look, resources, {}, 1);
        }
    }

    void show(const State& s, Matrix& text, const std::string& codes) {
        if (!s.font) return;
        s.font->each(codes, [&](const Glyph& g, bool space) {
            const Matrix place = Matrix{s.size * s.scale, 0, 0, s.size, 0, s.rise} * text * s.page;
            const double advance = g.width * s.size * s.scale;
            put(g, place, g.width);
            text = Matrix{1, 0, 0, 1, advance + (s.charSpace + (space ? s.wordSpace : 0)) * s.scale, 0} * text;
        });
    }

    // Adds a character, with a space or line break if there is a gap between it and the last one.
    void put(const Glyph& g, const Matrix& m, double width) {
        if (out_.size() > kMaxText) throw Error("the PDF contains too much text");
        if (g.text.empty()) {
            ++unknown_;
        } else {
            ++known_;
        }
        const double size = std::hypot(m.c, m.d), along = std::hypot(m.a, m.b);
        if (!(size > 0) || !(along > 0) || !std::isfinite(size + along + m.e + m.f)) return;
        const double ux = m.a / along, uy = m.b / along;
        const bool blank = g.text.empty() || (g.text.size() == 1 && uni::isSpace(g.text[0]));
        if (!blank) {
            // Some programs make bold letters by drawing each one twice, a hair apart.
            if (hasLast_ && g.text == last_ && std::hypot(m.e - lastX_, m.f - lastY_) < std::min(0.08 * size, 0.3 * std::abs(width) * along)) return;
            if (hasLast_) {
                const double dx = m.e - endX_, dy = m.f - endY_;
                const double gap = dx * ux + dy * uy, drop = std::abs(dy * ux - dx * uy), em = std::max(size, lastSize_);
                const bool turned = ux * lastUx_ + uy * lastUy_ < 0.9;
                if (turned || drop > 1.7 * em || (drop > 0.7 * em && size > 1.15 * lastSize_) || (drop > 0.7 * em && lastSize_ > 1.15 * size)) {
                    out_ += '\n';
                } else if (drop > 0.7 * em) {
                    // A new line of the same paragraph; a word divided at its end is put together again.
                    const bool divided = out_.size() > 1 && out_.back() == '-' && std::isalpha(static_cast<unsigned char>(out_[out_.size() - 2])) &&
                                         g.text[0] >= 'a' && g.text[0] <= 'z';
                    const bool number = out_.size() > 1 && out_.back() == '-' && std::isalnum(static_cast<unsigned char>(out_[out_.size() - 2])) &&
                                        g.text[0] >= '0' && g.text[0] <= '9';  // "SC-" and "13" keep their hyphen
                    if (divided) out_.pop_back();
                    else if (!number) out_ += ' ';
                } else if (gap > 0.17 * em || gap < -1.0 * em) {
                    out_ += ' ';
                }
            }
            for (char32_t c : g.text)
                if (c != '\f') uni::append(out_, c);
        } else if (!g.text.empty() && hasLast_) {
            out_ += ' ';
        }
        if (blank && !hasLast_) return;
        endX_ = m.e + width * m.a;
        endY_ = m.f + width * m.b;
        lastSize_ = size;
        lastX_ = m.e;
        lastY_ = m.f;
        last_ = g.text;
        lastUx_ = ux;
        lastUy_ = uy;
        hasLast_ = true;
    }

    const File& file_;
    std::map<double, std::shared_ptr<const Font>> fonts_;
    std::string out_;
    size_t operations_ = 0, known_ = 0, unknown_ = 0;
    bool hasLast_ = false;
    double endX_ = 0, endY_ = 0, lastSize_ = 1, lastUx_ = 1, lastUy_ = 0, lastX_ = 0, lastY_ = 0;
    std::u32string last_;
};

}  // namespace

std::string pdfText(std::span<const uint8_t> file) {
    const File f(std::string_view(reinterpret_cast<const char*>(file.data()), file.size()));
    return Reader(f).read();
}

}  // namespace vs
