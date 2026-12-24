// Links everyday wording to the terms that documents use, so that "our files are locked and
// they want money" finds the ransomware procedure.
//
// The glossary is public text that ships with the program. It never sees documents or users, so
// what it adds to a question cannot reveal anything about them. It changes only the question's
// vector: editing it does not require importing documents again.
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

    // The entry closest to a question, if any is close, and how strongly it applies (0..1).
    struct Match {
        const std::string* terms = nullptr;
        double weight = 0;
        std::string shown() const { return terms && weight >= 0.4 ? *terms : ""; }  // worth telling the user about
    };
    // Moves the question's vector towards the matching entry.
    Match apply(std::vector<float>& question, const Embedder& model) const;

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
