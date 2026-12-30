#include "evidence.hpp"

#include <algorithm>
#include <set>
#include <vector>

#include "text.hpp"

namespace vs {
namespace {

using Words = std::set<std::string_view>;

struct Word {
    std::string_view raw;
    std::string low;
    bool title = false;   // Capital letter followed by lower case
    bool number = false;  // digits, with , or . inside
    bool starts = false;  // first word of a sentence or line
    char before = ' ';    // the character in front of it
    bool money = false;   // follows a currency sign
};

bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || static_cast<unsigned char>(c) >= 0x80; }
bool digit(char c) { return c >= '0' && c <= '9'; }

std::vector<Word> split(std::string_view s) {
    std::vector<Word> out;
    bool starts = true;
    for (size_t i = 0; i < s.size();) {
        if (!letter(s[i]) && !digit(s[i])) {
            if (s[i] == '.' || s[i] == '!' || s[i] == '?' || s[i] == '\n' || s[i] == ':') starts = true;
            ++i;
            continue;
        }
        const size_t b = i;
        const bool number = digit(s[i]);
        while (i < s.size() && (letter(s[i]) || digit(s[i]) || (s[i] == '\'' && i + 1 < s.size() && letter(s[i + 1])) ||
                                (number && (s[i] == ',' || s[i] == '.') && i + 1 < s.size() && digit(s[i + 1]))))
            ++i;
        Word w;
        w.raw = s.substr(b, i - b);
        for (char c : w.raw) w.low += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        w.number = std::all_of(w.raw.begin(), w.raw.end(), [](char c) { return digit(c) || c == ',' || c == '.'; });
        w.title = w.raw.size() > 1 && w.raw[0] >= 'A' && w.raw[0] <= 'Z' && w.raw[1] >= 'a' && w.raw[1] <= 'z';
        w.starts = starts;
        w.before = b ? s[b - 1] : ' ';
        size_t p = b;
        while (p && s[p - 1] == ' ') --p;
        const auto sign = s.substr(0, p);
        w.money = w.number && (sign.ends_with("$") || sign.ends_with("\xE2\x82\xAC") || sign.ends_with("\xC2\xA3") || sign.ends_with("\xC2\xA5"));
        starts = false;
        out.push_back(std::move(w));
    }
    return out;
}

const Words kUnits = {"second", "seconds", "minute", "minutes", "hour", "hours", "day", "days", "week", "weeks", "month",
                      "months", "quarter", "quarters", "year", "years", "fortnight", "decade", "decades"};
const Words kRepeats = {"hourly", "daily", "nightly", "weekly", "monthly", "quarterly", "annually", "annual", "yearly", "twice",
                        "every", "biweekly", "indefinitely", "permanently"};
const Words kNumbers = {"two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven", "twelve", "thirteen",
                        "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen", "twenty", "thirty", "forty",
                        "fifty", "sixty", "seventy", "eighty", "ninety", "hundred", "thousand", "million", "dozen", "none"};
const Words kMonths = {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october",
                       "november", "december", "jan", "feb", "mar", "apr", "jun", "jul", "aug", "sep", "sept", "oct", "nov", "dec"};
const Words kDays = {"monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday", "noon", "midnight", "tomorrow", "today"};
const Words kEvents = {"before", "after", "upon", "until", "within", "once", "immediately"};
const Words kCurrency = {"dollar", "dollars", "euro", "euros", "pounds", "usd", "eur", "gbp", "cents", "free"};
const Words kCompanies = {"vendor", "supplier", "company", "firm", "provider", "contractor", "manufacturer", "brand", "agency", "business"};
const Words kRoles = {"manager", "director", "officer", "lead", "leader", "team", "department", "supervisor", "coordinator", "counsel",
                      "council", "committee", "administrator", "administrators", "owner", "engineer", "auditor", "operator", "custodian",
                      "desk", "personnel", "staff", "head", "chief", "president", "treasurer", "secretary", "accounting", "board",
                      "employee", "employees", "user", "users", "technician", "technicians", "cashier", "attendant", "sponsor", "operations",
                      "procurement", "facilities", "legal", "finance", "warden", "clerk", "nurse", "teacher", "landlord", "tenant"};
const Words kFirmWords = {"inc", "llc", "ltd", "limited", "gmbh", "corp", "corporation", "company", "co", "group", "services", "solutions",
                          "systems", "supplies", "partners", "holdings", "industries", "associates", "brothers", "bank", "agency",
                          "logistics", "technologies", "consulting", "university"};
// Common given names, only to tell "Laura Diaz" from "Laurel Paints". Unlisted names count as either.
const Words kGiven = {
    "aaron", "adam", "ahmed", "alan", "albert", "alex", "alexander", "alice", "amanda", "amy", "ana", "andrea", "andrew", "angela", "ann",
    "anna", "anne", "anthony", "arthur", "ashley", "barbara", "ben", "benjamin", "betty", "brandon", "brian", "carl", "carlos", "carol",
    "caroline", "catherine", "charles", "charlotte", "chen", "chloe", "chris", "christian", "christina", "christine", "christopher", "claire",
    "daniel", "david", "deborah", "dennis", "diana", "diane", "donald", "dorothy", "edward", "elena", "elizabeth", "ella", "emily", "emma",
    "eric", "erik", "ethan", "eva", "evelyn", "fatima", "frank", "gary", "george", "grace", "greg", "gregory", "hannah", "harry", "heather",
    "helen", "henry", "isabella", "jack", "jacob", "jake", "james", "jane", "janet", "jason", "jean", "jeffrey", "jennifer", "jessica",
    "joan", "joe", "john", "jonathan", "jose", "joseph", "joshua", "juan", "judith", "julia", "julie", "karen", "katherine", "kathleen",
    "keith", "kelly", "kenneth", "kevin", "kim", "kyle", "larry", "laura", "lauren", "leo", "liam", "linda", "lisa", "louis", "lucas",
    "lucy", "luis", "margaret", "maria", "marie", "mark", "martha", "martin", "mary", "matthew", "megan", "melissa", "mia", "michael",
    "michelle", "mohammed", "nancy", "natalie", "nathan", "nicholas", "nicole", "nina", "noah", "oliver", "olivia", "omar", "pamela",
    "patricia", "patrick", "paul", "peter", "philip", "rachel", "ralph", "raymond", "rebecca", "richard", "robert", "roger", "ronald",
    "rosa", "rose", "ruth", "ryan", "sam", "samantha", "samuel", "sandra", "sara", "sarah", "scott", "sharon", "simon", "sofia", "sophia",
    "sophie", "stephanie", "stephen", "steven", "susan", "teresa", "theresa", "thomas", "tim", "timothy", "tom", "tyler", "victor",
    "victoria", "vincent", "virginia", "walter", "wayne", "william", "zoe", "dr", "mr", "mrs", "ms"};

bool has(const Words& set, const Word& w) { return set.contains(w.low); }

bool isMoney(const std::vector<Word>& w, size_t i) {
    return w[i].money || (w[i].low == "free" && i > 0) ||
           (i > 0 && has(kCurrency, w[i]) && (w[i - 1].number || has(kNumbers, w[i - 1])));
}
bool isAmount(const Word& w) { return (w.number && !w.money) || has(kNumbers, w); }
bool isSpan(const std::vector<Word>& w, size_t i) {
    if (has(kRepeats, w[i])) return true;
    return has(kUnits, w[i]) && i > 0 && (isAmount(w[i - 1]) || w[i - 1].low == "one" || w[i - 1].low == "a" || w[i - 1].low == "each" ||
                                          w[i - 1].low == "per" || (w[i - 1].low == "business" && i > 1 && isAmount(w[i - 2])));
}
bool isCalendar(const std::vector<Word>& w, size_t i) {
    if (has(kDays, w[i])) return true;
    if (w[i].title && has(kMonths, w[i]))  // "May" alone is usually a verb or a name
        return w[i].low != "may" || (i + 1 < w.size() && w[i + 1].number) || (i > 0 && w[i - 1].number);
    if (!w[i].number || i + 2 >= w.size() || !w[i + 1].number || !w[i + 2].number) return false;
    return (w[i + 1].before == '-' && w[i + 2].before == '-') || (w[i + 1].before == '/' && w[i + 2].before == '/');
}
bool isCount(const std::vector<Word>& w, size_t i) {
    static const Words kLabels = {"section", "version", "part", "page", "room", "no", "number", "chapter", "step", "form", "v", "level"};
    if (!isAmount(w[i])) return false;
    if (w[i].before == '-' || w[i].before == '/' || w[i].before == '#') return false;  // AC-7, 2027-03-01, #12
    if (i > 0 && (has(kLabels, w[i - 1]) || (w[i - 1].title && has(kMonths, w[i - 1])))) return false;
    if (i > 1 && w[i].raw.size() == 4 && w[i - 1].number && w[i - 2].title && has(kMonths, w[i - 2])) return false;  // the year of a date
    if (i + 3 < w.size() && w[i + 1].low == "in" && (w[i + 3].low == "morning" || w[i + 3].low == "evening" || w[i + 3].low == "afternoon"))
        return false;
    if (i + 1 < w.size()) {
        const Word& n = w[i + 1];
        if (has(kUnits, n) || has(kCurrency, n) || n.low == "am" || n.low == "pm" || (n.title && has(kMonths, n))) return false;
        if (n.number && (n.before == '-' || n.before == '/' || n.before == ':')) return false;
    }
    return true;
}
// Two or more capitalized words in a row that are not simply the subject of the question.
bool isName(const std::vector<Word>& w, size_t i, const std::set<std::string>& asked, bool company) {
    if (i + 1 >= w.size() || !w[i].title || !w[i + 1].title || w[i + 1].starts || w[i + 1].before != ' ') return false;
    if (asked.contains(w[i].low) && asked.contains(w[i + 1].low)) return false;
    // "Ask Laura Diaz": the capital of the first word only marks the start of the sentence.
    if (analyze(w[i].raw).empty()) return false;  // "The Aldgate kitchen"
    if (w[i].starts && (has(kGiven, w[i + 1]) || (i + 2 < w.size() && w[i + 2].title && w[i + 2].before == ' '))) return false;
    if (has(kMonths, w[i + 1]) || has(kDays, w[i]) || has(kDays, w[i + 1])) return false;
    const bool firm = has(kFirmWords, w[i + 1]) || (i + 2 < w.size() && w[i + 2].title && has(kFirmWords, w[i + 2]));
    const bool given = has(kGiven, w[i]);
    return company ? firm || !given : given || !firm;
}

}  // namespace

Need needOf(std::string_view question) {
    const auto w = split(question);
    for (size_t i = 0; i < w.size(); ++i) {
        const auto next = [&](size_t k) { return i + k < w.size() ? std::string_view(w[i + k].low) : std::string_view(); };
        if (w[i].low == "how") {
            if (next(1) == "much") {
                if (next(2) == "time" || next(2) == "notice") return Need::Span;
                if (next(2) == "is" || next(2) == "are" || next(2) == "was" || next(2) == "money") return Need::Money;
                static const Words kPaying = {"cost", "costs", "charge", "charged", "pay", "paid", "earn", "spend", "spent", "owe"};
                return std::any_of(w.begin(), w.end(), [](const Word& x) { return has(kPaying, x); }) ? Need::Money : Need::Anything;
            }
            if (next(1) == "many") return kUnits.contains(next(2)) ? Need::Span : Need::Count;
            if (next(1) == "long" || next(1) == "often" || next(1) == "soon" || next(1) == "frequently") return Need::Span;
        }
        if (w[i].low == "who" || w[i].low == "whom") return Need::Person;
        if (w[i].low == "when") return i == 0 || next(1) == "is" || next(1) == "does" || next(1) == "do" ? Need::Date : Need::Anything;
        if (w[i].low == "what" || w[i].low == "which") {
            if (kCompanies.contains(next(1))) return Need::Company;
            if (next(1) == "date" || next(1) == "day" || next(1) == "deadline") return Need::Date;
            static const Words kPrices = {"price", "cost", "fee", "charge", "deposit", "salary", "budget", "rate", "tuition", "fine", "rent"};
            if (next(1) == "is" || next(1) == "are" || next(1) == "was")
                for (size_t k = i + 2; k < w.size() && k < i + 9; ++k) {
                    if (w[k].low == "of" || w[k].low == "for" || w[k].low == "policy" || w[k].low == "process") break;
                    if (has(kPrices, w[k])) return Need::Money;
                    if (w[k].low == "deadline" || w[k].low == "date") return Need::Date;
                }
        }
    }
    return Need::Anything;
}

bool asksForFact(std::string_view question) {
    static const Words kAsking = {"who", "whom", "whose", "what", "when", "where", "which", "why", "how"};
    const auto w = split(question);
    return std::any_of(w.begin(), w.end(), [](const Word& x) { return kAsking.contains(std::string_view(x.low).substr(0, x.low.find('\''))); });
}

std::string missingEvidence(std::string_view question, std::string_view passage, std::string_view name, bool certain) {
    const auto asked = split(question), found = split(passage);
    // "How much is Marlow parking?" A passage that never mentions Marlow is about something else.
    std::set<std::string> terms;
    for (auto text : {passage, name})
        for (Term& t : analyze(text)) terms.insert(std::move(t.text));
    for (size_t i = 1; i < asked.size() && !certain; ++i) {
        if (!asked[i].title || asked[i].starts) continue;
        for (const Term& t : analyze(asked[i].raw))
            if (t.text != "s" && !terms.contains(t.text)) return  // "Marlow's" is Marlow
                "\xE2\x80\x9C" + std::string(asked[i].raw) + "\xE2\x80\x9D does not appear in this passage.";
    }
    std::set<std::string> subject;
    for (auto& w : asked) subject.insert(w.low);
    const auto any = [&](auto&& test) {
        for (size_t i = 0; i < found.size(); ++i)
            if (test(i)) return true;
        return false;
    };
    switch (needOf(question)) {
        case Need::Money: return any([&](size_t i) { return isMoney(found, i); }) ? "" : "No amount of money in this passage.";
        case Need::Count: return any([&](size_t i) { return isCount(found, i); }) ? "" : "No matching number in this passage.";
        case Need::Span: return any([&](size_t i) { return isSpan(found, i); }) ? "" : "No length of time in this passage.";
        case Need::Date:
            return any([&](size_t i) { return isCalendar(found, i) || isSpan(found, i) || has(kEvents, found[i]); }) ? ""
                       : "No date or time in this passage.";
        case Need::Person:
            return any([&](size_t i) { return has(kRoles, found[i]) || found[i].low.ends_with("master") || isName(found, i, subject, false); }) ? "" : "No person or role in this passage.";
        case Need::Company: return any([&](size_t i) { return isName(found, i, subject, true); }) ? "" : "No company name in this passage.";
        case Need::Anything: break;
    }
    return "";
}

}  // namespace vs
