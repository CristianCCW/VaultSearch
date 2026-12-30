// Does a passage hold the kind of fact a question asks for? A plain check of words and numbers.
// It never produces an answer and never changes the order of results. It only says when the best
// passage is about the topic but visibly lacks, say, any amount of money.
#pragma once
#include <string>
#include <string_view>

namespace vs {

enum class Need { Anything, Count, Money, Span, Date, Person, Company };
Need needOf(std::string_view question);

// "Who signs?" and "how long?", but not "is it open?" or a few keywords.
bool asksForFact(std::string_view question);

// Empty if nothing is visibly missing, otherwise a short reason to show next to the result.
// `name` is the document's file name, which counts as part of the passage for the subject only.
// With `certain`, a model is sure to have found the answer there. Then an absent name is no objection,
// because a passage may say "the city" for "Warsaw".
std::string missingEvidence(std::string_view question, std::string_view passage, std::string_view name = {}, bool certain = false);

}  // namespace vs
