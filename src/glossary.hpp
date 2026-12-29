// Links everyday wording to the terms that documents use, so that "our files are locked and
// they want money" finds the ransomware procedure.
//
// The glossary is public text that ships with the program. It changes only the vector of a
// question, so editing it does not require importing documents again.
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace vs {

class Embedder;

inline constexpr const char* kGlossaryFile = "glossary.txt";  // in the models folder

class Glossary {
public:
    // Reads "official terms | everyday phrase; everyday phrase" lines. Vectors of phrases that
    // are not in the accompanying file of precomputed vectors are computed.
    Glossary(const std::filesystem::path& file, const Embedder& model);

    struct Match {
        const std::string* terms = nullptr;
        const std::vector<float>* vector = nullptr;  // of the terms, weighted like a question
        double similarity = 0;                       // of the closest phrase to the question
        double weight = 0;                           // how strongly the entry applies, 0..1
        double own = 1;                              // the best similarity of a readable document to the question itself
        std::string shown() const { return terms && weight >= 0.2 ? *terms : ""; }  // worth telling the user about
    };
    Match closest(const std::vector<float>& question, const Embedder& model) const;
    // Moves the question towards the entry if its phrase is a better match than `best`, the
    // similarity of the best document the user may read. A question that the documents already
    // answer in its own words is left alone.
    static void link(std::vector<float>& question, Match& match, double best);

    // Writes the precomputed vectors that the constructor looks for.
    static void pack(const std::filesystem::path& file, const Embedder& model);
    static std::filesystem::path vectorsOf(const std::filesystem::path& file);

    size_t size() const { return entries_.size(); }

private:
    struct Entry {
        std::string terms;
        std::vector<float> vector;  // weighted like a question
        std::vector<std::string> phrases;
        std::vector<float> phraseVectors;  // each encoder's part has unit length, like a passage
    };
    static std::vector<Entry> parse(const std::filesystem::path& file);

    std::vector<Entry> entries_;
};

}  // namespace vs
