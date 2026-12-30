#include "platform.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// windows.h must come first
#include <bcrypt.h>
#include <shellapi.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <spawn.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
extern char** environ;
#endif

namespace fs = std::filesystem;

namespace vs {

void randomBytes(std::span<uint8_t> out) {
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        throw Error("system random generator failed");
#else
    size_t done = 0;
    while (done < out.size()) {
        size_t want = std::min<size_t>(out.size() - done, 256);
        if (getentropy(out.data() + done, want) != 0) throw Error("system random generator failed");
        done += want;
    }
#endif
}

Bytes readFile(const fs::path& p) {
    std::error_code ec;
    if (fs::is_directory(p, ec)) throw Error(p.string() + " is a folder, not a file");
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    if (!f) throw Error("cannot open " + p.string());
    auto n = f.tellg();
    if (n < 0) throw Error("cannot read " + p.string());
    Bytes b(static_cast<size_t>(n));
    f.seekg(0);
    f.read(reinterpret_cast<char*>(b.data()), n);
    if (!f) throw Error("cannot read " + p.string());
    return b;
}

std::string readTextFile(const fs::path& p) {
    Bytes b = readFile(p);
    return std::string(b.begin(), b.end());
}

namespace {

enum class OpenMode { truncate, append };

void writeDurable(const fs::path& p, std::span<const uint8_t> data, OpenMode mode) {
#ifdef _WIN32
    HANDLE h = CreateFileW(p.c_str(), mode == OpenMode::append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ,
                           nullptr, mode == OpenMode::append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) throw Error("cannot write " + p.string());
    size_t done = 0;
    bool ok = true;
    while (ok && done < data.size()) {
        DWORD n = 0;
        DWORD want = static_cast<DWORD>(std::min<size_t>(data.size() - done, 1u << 26));
        ok = WriteFile(h, data.data() + done, want, &n, nullptr) && n > 0;
        done += n;
    }
    ok = ok && FlushFileBuffers(h);
    CloseHandle(h);
#else
    int flags = O_WRONLY | O_CREAT | O_CLOEXEC | (mode == OpenMode::append ? O_APPEND : O_TRUNC);
    int fd = ::open(p.c_str(), flags, 0600);
    if (fd < 0) throw Error("cannot write " + p.string());
    size_t done = 0;
    bool ok = true;
    while (ok && done < data.size()) {
        ssize_t n = ::write(fd, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR) continue;
        ok = n > 0;
        if (ok) done += static_cast<size_t>(n);
    }
    ok = ::fsync(fd) == 0 && ok;
    ok = ::close(fd) == 0 && ok;
#endif
    if (!ok) throw Error("write failed: " + p.string());
}

}  // namespace

void writeFileAtomic(const fs::path& p, std::span<const uint8_t> data) {
    uint8_t rnd[4];
    randomBytes(rnd);
    char suffix[16];
    std::snprintf(suffix, sizeof suffix, ".tmp%02x%02x%02x%02x", rnd[0], rnd[1], rnd[2], rnd[3]);
    fs::path tmp = p;
    tmp += suffix;
    std::error_code ec;
    try {
        writeDurable(tmp, data, OpenMode::truncate);
    } catch (...) {
        fs::remove(tmp, ec);
        throw;
    }
#ifdef _WIN32
    // A reader that has the target open makes the replace fail; retry. Reading a large index takes a while.
    for (int attempt = 0;; ++attempt) {
        if (MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) break;
        if (attempt == 500) {
            fs::remove(tmp, ec);
            throw Error("cannot replace " + p.string());
        }
        Sleep(20);
    }
#else
    fs::rename(tmp, p, ec);
    if (ec) {
        std::error_code ignored;
        fs::remove(tmp, ignored);
        throw Error("cannot replace " + p.string());
    }
    fs::path dir = p.has_parent_path() ? p.parent_path() : fs::path(".");
    if (int fd = ::open(dir.c_str(), O_RDONLY | O_CLOEXEC); fd >= 0) {
        ::fsync(fd);
        ::close(fd);
    }
#endif
}

void appendFileDurable(const fs::path& p, std::span<const uint8_t> data) { writeDurable(p, data, OpenMode::append); }

void createPrivateDirectory(const fs::path& p) {
    std::error_code ec;
    fs::create_directories(p, ec);
    if (!fs::is_directory(p)) throw Error("cannot create directory " + p.string());
#ifndef _WIN32
    fs::permissions(p, fs::perms::owner_all, fs::perm_options::replace, ec);
    if (ec) throw Error("cannot restrict permissions on " + p.string());
#endif
}

FileLock::FileLock(const fs::path& p) {
#ifdef _WIN32
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw Error("cannot open lock file " + p.string());
    OVERLAPPED ov{};
    if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &ov)) {
        CloseHandle(h);
        throw Error("cannot lock " + p.string());
    }
    handle_ = reinterpret_cast<intptr_t>(h);
#else
    int fd = ::open(p.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) throw Error("cannot open lock file " + p.string());
    int r;
    do {
        r = ::flock(fd, LOCK_EX);
    } while (r != 0 && errno == EINTR);
    if (r != 0) {
        ::close(fd);
        throw Error("cannot lock " + p.string());
    }
    handle_ = fd;
#endif
}

FileLock::~FileLock() {
#ifdef _WIN32
    CloseHandle(reinterpret_cast<HANDLE>(handle_));
#else
    ::close(static_cast<int>(handle_));
#endif
}

fs::path userStateDirectory() {
    // An empty or relative value would mean another folder each time, and rollbacks would go unnoticed.
    const auto usable = [](const std::optional<std::string>& dir) { return dir && u8path(*dir).is_absolute(); };
    if (auto dir = envVar("VAULTSEARCH_STATE_DIR"); dir && !dir->empty()) return u8path(*dir);
#ifdef _WIN32
    if (auto dir = envVar("LOCALAPPDATA"); usable(dir)) return u8path(*dir) / "VaultSearch";
#else
    if (auto dir = envVar("XDG_STATE_HOME"); usable(dir)) return u8path(*dir) / "vaultsearch";
    if (auto dir = envVar("HOME"); usable(dir)) return u8path(*dir) / ".local" / "state" / "vaultsearch";
#endif
    throw Error("cannot find a folder for program state; set VAULTSEARCH_STATE_DIR to one outside the vault");
}

std::string promptHidden(const std::string& prompt) {
    std::cerr << prompt << std::flush;
    std::string line;
#ifdef _WIN32
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD old = 0;
    bool console = GetConsoleMode(in, &old);
    if (console) SetConsoleMode(in, old & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
    bool ok = static_cast<bool>(std::getline(std::cin, line));
    if (console) SetConsoleMode(in, old);
#else
    termios old{};
    bool console = tcgetattr(STDIN_FILENO, &old) == 0;
    if (console) {
        termios hidden = old;
        hidden.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden);
    }
    bool ok = static_cast<bool>(std::getline(std::cin, line));
    if (console) tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
#endif
    std::cerr << "\n";
    if (!ok) throw Error("no input");
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return line;
}

#ifdef _WIN32
namespace {
std::string toUtf8(const wchar_t* w) {
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(std::max(len, 1)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), len, nullptr, nullptr);
    s.resize(s.size() - 1);
    return s;
}
}  // namespace
#endif

std::vector<std::string> utf8Args(int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    (void)argc;
    (void)argv;
    SetConsoleOutputCP(CP_UTF8);
    int n = 0;
    LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!w) throw Error("cannot read command line");
    for (int i = 0; i < n; ++i) out.push_back(toUtf8(w[i]));
    LocalFree(w);
#else
    for (int i = 0; i < argc; ++i) out.emplace_back(argv[i]);
#endif
    return out;
}

std::optional<std::string> envVar(const char* name) {
#ifdef _WIN32
    // The wide interface, because user names in paths may contain any character.
    const std::wstring key(name, name + std::strlen(name));
    std::wstring value(32768, L'\0');  // the documented maximum
    const DWORD n = GetEnvironmentVariableW(key.c_str(), value.data(), static_cast<DWORD>(value.size()));
    if (n == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND) return std::nullopt;
    value.resize(n);
    std::string out = toUtf8(value.c_str());
    SecureZeroMemory(value.data(), value.size() * sizeof(wchar_t));  // it may be a passphrase
    return out;
#else
    const char* v = std::getenv(name);
    return v ? std::optional<std::string>(v) : std::nullopt;
#endif
}

void showError(const std::string& message) {
#ifdef _WIN32
    MessageBoxW(nullptr, u8path(message).c_str(), L"VaultSearch", MB_OK | MB_ICONERROR);
#else
    std::cerr << message << "\n";
#endif
}

void openInBrowser(const std::string& url) {
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", std::filesystem::path(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
#ifdef __APPLE__
    std::string tool = "open";
#else
    std::string tool = "xdg-open";
#endif
    std::string arg = url;
    char* argv[] = {tool.data(), arg.data(), nullptr};
    pid_t pid;
    (void)posix_spawnp(&pid, tool.c_str(), nullptr, nullptr, argv, environ);
#endif
}

void disableCoreDumps() {
#ifndef _WIN32
    rlimit none{0, 0};
    (void)setrlimit(RLIMIT_CORE, &none);
#endif
}

std::string forTerminal(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        auto c = static_cast<uint8_t>(s[i]);
        if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7f) continue;
        if (c == 0xC2 && i + 1 < s.size() && static_cast<uint8_t>(s[i + 1]) < 0xA0) {  // C1 controls
            ++i;
            continue;
        }
        out += s[i];
    }
    return out;
}

std::string utcNow() { return utcTime(std::time(nullptr)); }

std::string utcTime(std::time_t t) {
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

}  // namespace vs
