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
    static std::string folderName(const std::filesystem::path& path);
    static std::filesystem::path pickFolder();
    static nlohmann::json record(const Document& doc);
    nlohmann::json verify(const Document& doc) const;
    nlohmann::json manage(Vault& vault, const Embedder& model, ThreadPool& pool,
                          const std::string& action, const std::string& id) const;
};
}  // namespace vs
