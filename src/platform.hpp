// Operating-system services: files, locks, randomness, console input.
#pragma once
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace vs {

using Bytes = std::vector<uint8_t>;

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void randomBytes(std::span<uint8_t> out);  // CSPRNG; throws rather than return weak bytes

Bytes readFile(const std::filesystem::path& p);
std::string readTextFile(const std::filesystem::path& p);
// Writes to a temporary file, flushes it to disk, then renames over the target, so a crash
// leaves either the old or the new content. New files are readable by the owner only (POSIX).
void writeFileAtomic(const std::filesystem::path& p, std::span<const uint8_t> data);
void appendFileDurable(const std::filesystem::path& p, std::span<const uint8_t> data);
void createPrivateDirectory(const std::filesystem::path& p);

// Exclusive advisory lock between processes (and between instances in one process).
class FileLock {
public:
    explicit FileLock(const std::filesystem::path& p);
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;

private:
    intptr_t handle_;
};

// Where this user's programs keep their state, outside any vault. VAULTSEARCH_STATE_DIR overrides it.
std::filesystem::path userStateDirectory();

std::string promptHidden(const std::string& prompt);
std::vector<std::string> utf8Args(int argc, char** argv);  // also sets the Windows console to UTF-8
std::optional<std::string> envVar(const char* name);
void showError(const std::string& message);  // a message box on Windows
void openInBrowser(const std::string& url);  // best effort; `url` must be trusted
void disableCoreDumps();                     // a crash must not write keys and documents to disk
// Removes control characters, so that document text cannot send commands to the terminal.
std::string forTerminal(std::string_view s);
std::string utcNow();  // 2026-01-31T12:00:00Z
std::string utcTime(std::time_t t);

inline std::filesystem::path u8path(const std::string& s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

}  // namespace vs
