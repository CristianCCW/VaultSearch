#include "helpers.hpp"
#include "evidence.hpp"

TEST_SUITE_BEGIN("evidence");
TEST_CASE("questions are sorted by the kind of fact they need") {
    CHECK(needOf("How much does the Marlow permit cost?") == Need::Money);
    CHECK(needOf("What is the replacement fee?") == Need::Money);
    CHECK(needOf("How much water does it hold?") == Need::Anything);
    CHECK(needOf("How many chairs fit?") == Need::Count);
    CHECK(needOf("How many days do we keep footage?") == Need::Span);
    CHECK(needOf("How often are logs reviewed?") == Need::Span);
    CHECK(needOf("When is the audit?") == Need::Date);
    CHECK(needOf("Who approves travel?") == Need::Person);
    CHECK(needOf("Which vendor repairs the lift?") == Need::Company);
    CHECK(needOf("What is the policy for late fees?") == Need::Anything);
    CHECK(needOf("AC-7") == Need::Anything);
    CHECK(needOf("") == Need::Anything);
}
TEST_CASE("a passage is only called lacking when the kind of fact is visibly absent") {
    const auto lacks = [](const char* q, const char* p) { return !missingEvidence(q, p).empty(); };
    CHECK_FALSE(lacks("How much is the deposit?", "The deposit is $ 40."));
    CHECK_FALSE(lacks("How much is the deposit?", "Pay forty euros at the desk."));
    CHECK(lacks("How much is the deposit?", "Pay the deposit within 40 days."));
    CHECK_FALSE(lacks("How many chairs are there?", "There are 1,200 chairs."));
    CHECK(lacks("How many chairs are there?", "See AC-7, section 4.2. Chairs cost $30 and arrive June 8, 2028 at 9 am."));
    CHECK_FALSE(lacks("How long do we keep invoices?", "Keep invoices for seven years."));
    CHECK_FALSE(lacks("How often are logs reviewed?", "Logs are reviewed weekly."));
    CHECK(lacks("How often are logs reviewed?", "Logs are reviewed by 3 people."));
    CHECK_FALSE(lacks("When is the audit?", "The audit is on 2027-03-01."));
    CHECK_FALSE(lacks("When is the audit?", "The audit is due in May 2027."));
    CHECK(lacks("When is the audit?", "Auditors may ask for the file."));
    CHECK_FALSE(lacks("Who approves travel?", "The security director approves it."));
    CHECK_FALSE(lacks("Who approves travel?", "Ask Laura Diaz first."));
    CHECK(lacks("Which vendor paints the hall?", "Ask Laura Diaz first."));
    CHECK_FALSE(lacks("Which vendor paints the hall?", "The hall is painted by Laurel Paints."));
    CHECK(lacks("How do we book Marlow parking?", "Granite parking is booked online."));
    CHECK_FALSE(lacks("What is the access policy?", "Anything at all."));
    CHECK_FALSE(lacks("AC-7", "Unsuccessful logon attempts"));
    CHECK(missingEvidence("Is Marlow open?", "The site is open.", "Sites/Marlow.txt").empty());
}
TEST_CASE("evidence checks survive malformed text") {
    std::mt19937 rng(5);
    for (int i = 0; i < 3000; ++i) {
        std::string q = "When is ", p;
        for (int k = 0; k < 40; ++k) {
            q += static_cast<char>(rng());
            p += " .,-/$\xE2\x82\xAC" "19aZMay"[rng() % 16];
            if (rng() % 4 == 0) p += static_cast<char>(rng());
        }
        (void)missingEvidence(q, p, q);
        (void)missingEvidence("How many", p);
    }
}
TEST_SUITE_END();
