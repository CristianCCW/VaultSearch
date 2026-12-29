#include "personal.hpp"
#include "text.hpp"
#include <algorithm>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#endif

namespace vs {
namespace fs = std::filesystem;
using nlohmann::json;

AccessContext PersonalLibrary::reader() {
    AccessContext who;
    who.user_ = "personal";
    return who; // No roles, PUBLIC clearance only.
}

std::string PersonalLibrary::folderName(const fs::path& p) {
    auto s = p.generic_u8string();
    return {s.begin(), s.end()};
}

fs::path PersonalLibrary::pickFolder() {
#ifdef _WIN32
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) throw Error("Cannot initialize the Windows picker.");
    struct Cleanup { ~Cleanup() { CoUninitialize(); } } cleanup;
    BROWSEINFOW info{};
    info.lpszTitle = L"Choose a folder of fictional UTF-8 text files for VaultSearch";
    info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_NONEWFOLDERBUTTON;
    auto item = SHBrowseForFolderW(&info);
    if (!item) return {};
    wchar_t path[MAX_PATH]{};
    bool ok = SHGetPathFromIDListW(item, path) != 0;
    CoTaskMemFree(item);
    if (!ok) throw Error("Choose a local folder with a shorter path.");
    return path;
#else
    throw Error("Pass the folder as the first argument to personal.");
#endif
}

namespace {
bool supported(const fs::path& p) {
    auto ext = p.extension().string();
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return ext == ".txt";
}
bool linked(const fs::path& file) {
#ifdef _WIN32
    auto attributes = GetFileAttributesW(file.c_str());
    return attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return fs::is_symlink(file);
#endif
}
// One folder, no recursion or links. The same bytes supply the digest and text.
struct Original {
    std::string state, digest, text;
};
Original readOriginal(const fs::path& root, const std::string& id) {
    if (id.empty() || id.find_first_of("/\\:") != std::string::npos || id.find('\0') != std::string::npos ||
        id.size() > 1000 || !uni::isValidUtf8(id)) return {"invalid path", {}, {}};
    try {
        const auto name = u8path(id);
        if (name != name.filename() || !supported(name)) return {"unsupported", {}, {}};
        if (!fs::is_directory(root) || linked(root) || fs::canonical(root) != root) return {"folder unavailable", {}, {}};
        const auto file = root / name;
        if (!fs::exists(file)) return {"missing", {}, {}};
        if (linked(file) || !fs::is_regular_file(file) || fs::canonical(file).parent_path() != root)
            return {"not a regular local file", {}, {}};
        if (fs::file_size(file) > 1024 * 1024) return {"over 1 MiB", {}, {}};
        auto bytes = readFile(file);
        auto digest = toHex(blake2b(bytes));
        std::string text(bytes.begin(), bytes.end());
        if (text.starts_with("\xef\xbb\xbf")) text.erase(0, 3);
        if (!uni::isValidUtf8(text) || text.find('\0') != std::string::npos) return {"invalid UTF-8 text", digest, {}};
        if (text.find_first_not_of(" \t\r\n") == std::string::npos) return {"empty", digest, {}};
        return {"ok", digest, std::move(text)};
    } catch (const std::exception&) {
        return {"unreadable", {}, {}};
    }
}
}  // namespace

// Reuse the serialized source field in personal vaults. No plaintext sidecar.
json PersonalLibrary::record(const Document& doc) {
    auto data = json::parse(doc.source, nullptr, false);
    if (!data.is_object() || data.value("schema", 0) != 1 || data.at("relative") != doc.id)
        throw Error("This is not a personal source record.");
    return data;
}

json PersonalLibrary::verify(const Document& doc) const {
    auto meta = record(doc);
    const auto now = readOriginal(root, doc.id);
    const bool changed = !now.digest.empty() && meta.at("digest").get<std::string>() != now.digest;
    meta["state"] = changed ? "changed" : now.state == "ok" ? "matched" : now.state;
    meta["checked"] = utcNow();
    if (now.state == "ok") meta["original"] = now.text;
    return meta;
}

json PersonalLibrary::manage(Vault& vault, const Embedder& model, ThreadPool& pool,
                             const std::string& action, const std::string& id) const {
    const auto version = vault.indexVersion();
    auto index = vault.loadIndex(pool);
    const auto who = reader();
    AuthorizedView view(*index, who);
    json report = json::array();
    std::vector<EmbeddedDocument> put;
    std::set<std::string> gone;
    const auto add = [&](const std::string& key) {
        auto original = readOriginal(root, key);
        if (original.state != "ok") {
            report.push_back({{"id",key},{"status",original.state == "unsupported" ? "unsupported" : "failed"},
                              {"reason",original.state}});
            return;
        }
        auto old = view.find(key);
        if (old && record(*old).at("digest") == original.digest) {
            report.push_back({{"id",key},{"status","unchanged"}});
            return;
        }
        Document doc;
        doc.title = doc.id = key;
        doc.text = std::move(original.text);
        doc.acl = {Level::Public, {"*"}, {}};
        doc.source = json{{"schema",1},{"relative",key},{"digest",original.digest},{"indexed",utcNow()}}.dump();
        put.push_back(embedDocument(std::move(doc),model,nullptr,&pool));
        report.push_back({{"id",key},{"status",old ? "updated" : "added"}});
    };
    if (action == "import") {
        if (linked(root) || fs::canonical(root) != root) throw Error("Folder unavailable.");
        for (const auto& f : fs::directory_iterator(root)) {
            const auto key = folderName(f.path().filename());
            if (linked(f.path()) || !f.is_regular_file())
                report.push_back({{"id",key},{"status","unsupported"},{"reason","subfolder or link"}});
            else add(key);
        }
    } else if (action != "list") {
        auto old = view.find(id);
        if (!old) throw Error("No such indexed document.");
        if (action == "verify") return verify(*old);
        if (action == "reindex") add(id);
        else if (action == "remove") gone.insert(id);
        else throw Error("Unknown action.");
    }
    if (!put.empty() || !gone.empty()) {
        vault.updateIndex(pool, [&](const Index& current) {
            if (vault.indexVersion() != version) throw Error("Index changed. Reload.");
            auto next = current.with(std::move(put),gone,pool);
            vault.audit().append("personal","library."+action,json{{"count",next->docCount()}}.dump());
            return next;
        });
        index = vault.loadIndex(pool);
    }
    AuthorizedView after(*index,who);
    json items = json::array();
    for (const auto& shard : after.shards())
        for (uint32_t i = 0; i < shard->docCount(); ++i)
            items.push_back(record(shard->doc(i)));
    return {{"folder",folderName(root.filename())},{"items",items},{"report",report}};
}
}  // namespace vs
