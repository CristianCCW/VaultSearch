#pragma once
#include "app.hpp"
#include "json.hpp"

namespace vs {
// Dedicated personal vault only. A launch grants a single, public-level session.
// The root comes exclusively from the native picker or operator command line.
struct LibraryProgress {
    std::mutex lock;
    size_t done = 0, total = 0;
    bool cancel = false;
    std::string phase = "Idle";
};
struct PersonalLibrary {
    std::filesystem::path root;
    LibraryProgress* progress = nullptr;
    static AccessContext reader();
    // Opens the vault of a library, or creates it. Throws if it holds user accounts.
    static std::shared_ptr<Vault> open(const std::filesystem::path& dir, const std::string& passphrase, const Embedder& model, bool create);
    static bool exists(const std::filesystem::path& dir);
    // Word pairs of a text, to recognize other versions of it. Resemblance is 0 to 1.
    static std::vector<uint64_t> outline(std::string_view text);
    static double resemblance(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b);
    static bool versionNames(const std::string& a, const std::string& b);  // "Plan v2.docx" and "Plan (copy).docx"
    static std::string folderName(const std::filesystem::path& path);
    static std::filesystem::path pickFolder();
    static nlohmann::json record(const Document& doc);
    nlohmann::json verify(const Document& doc) const;
    nlohmann::json manage(Vault& vault, const Embedder& model, ThreadPool& pool,
                          const std::string& action, const std::string& id) const;
};
}  // namespace vs
