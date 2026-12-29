#include "personal.hpp"
#include "text.hpp"
#include "extract.hpp"
#include <fstream>
#include <cstdio>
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
    info.lpszTitle = L"Choose a trusted local folder for VaultSearch (includes subfolders)";
    info.ulFlags = BIF_EDITBOX | BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_NONEWFOLDERBUTTON;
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
std::string extension(const fs::path& p) {
    auto ext = PersonalLibrary::folderName(p.extension());
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return ext == ".markdown" ? ".md" : ext;
}
bool linked(const fs::path& file) {
#ifdef _WIN32
    auto attributes = GetFileAttributesW(file.c_str());
    return attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return fs::is_symlink(file);
#endif
}
bool available(const fs::path& root) {
    return fs::is_directory(root) && !linked(root) && fs::canonical(root) == root;
}
struct Original {
    std::string state, digest, text;
};
Original readOriginal(const fs::path& root, const std::string& id) {
    if (id.empty() || id.find_first_of("\\:") != std::string::npos || id.find('\0') != std::string::npos ||
        id.size() > 1000 || !uni::isValidUtf8(id)) return {"invalid path", {}, {}};
    try {
        const auto name = u8path(id);
        if (name.has_root_path() || PersonalLibrary::folderName(name) != id) return {"invalid path",{},{}};
        if (!available(root)) return {"folder unavailable",{},{}};
        auto file = root;
        for (auto& part : name) {
            if (part.empty() || part == "." || part == ".." || part.native().back() == '.' ||
                part.native().back() == ' ') return {"invalid path",{},{}};
            file /= part;
            if (!fs::exists(file)) return {"missing",{},{}};
            if (linked(file)) return {"links are skipped",{},{}};
        }
        auto ext = extension(name);
        if (!canExtract(ext)) return {"unsupported",{},{}};
        if (!fs::is_regular_file(file) || fs::canonical(file) != file || fs::hard_link_count(file) != 1)
            return {"choose a regular file without links",{},{}};
        std::ifstream stream(file,std::ios::binary | std::ios::ate);
        if (!stream || stream.tellg() < 0) return {"cannot open file, check access",{},{}};
        auto length = static_cast<size_t>(stream.tellg());
        if (length > (16u << 20)) return {"file exceeds 16 MiB",{},{}};
        Bytes bytes(length);
        stream.seekg(0);
        if (!stream.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(length)) ||
            stream.peek() != std::char_traits<char>::eof()) return {"file changed while reading, retry",{},{}};

        auto digest = toHex(blake2b(bytes));
        try {
            auto text = extract(bytes,ext).text;
            if (text.size() > (2u << 20)) return {"extracted text exceeds 2 MiB",digest,{}};
            if (text.find('\0') != std::string::npos || !uni::isValidUtf8(text))
                return {"cannot decode as text",digest,{}};
            if (text.find_first_not_of(" \t\r\n") == std::string::npos) return {"contains no text",digest,{}};
            return {"ok",digest,std::move(text)};
        } catch (const Error& e) {
            return {e.what(),digest,{}};
        }
    } catch (const std::exception&) {
        return {"cannot read file, check access and try again",{},{}};
    }
}

void launchFile(const fs::path& file, bool reveal) {
#ifdef _WIN32
    if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) throw Error("Cannot initialize Windows shell.");
    struct Cleanup { ~Cleanup() { CoUninitialize(); } } cleanup;
    if (reveal) {
        PIDLIST_ABSOLUTE item = nullptr;
        const auto parsed = SHParseDisplayName(file.c_str(),nullptr,&item,0,nullptr);
        if (FAILED(parsed)) {
            std::fprintf(stderr,"Windows could not locate the item (%ld).\n",parsed);
            throw Error("Cannot locate file.");
        }
        auto hr = SHOpenFolderAndSelectItems(item,0,nullptr,0);
        CoTaskMemFree(item);
        if (FAILED(hr)) {
            std::fprintf(stderr,"Windows could not show the item (%ld).\n",hr);
            throw Error("Cannot show file.");
        }
    } else if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",file.c_str(),nullptr,nullptr,SW_SHOWNORMAL)) <= 32)
        throw Error("Cannot open file.");
#else
    (void)file;
    (void)reveal;
    throw Error("Requires Windows.");
#endif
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
    if (extension(u8path(doc.id)) == ".pdf") meta["page"] = nullptr;
    meta["checked"] = utcNow();
    if (now.state == "ok") meta["original"] = now.text;
    return meta;
}

json PersonalLibrary::manage(Vault& vault, const Embedder& model, ThreadPool& pool,
                             const std::string& action, const std::string& id) const {
    const bool preview = action == "preview";
    const bool batch = preview || action == "apply" || action == "import";
    const auto tick = [&](std::string phase, size_t done, size_t total) {
        if (!progress) return true;
        std::lock_guard guard(progress->lock);
        if (progress->cancel) return false;
        progress->phase = std::move(phase);
        progress->done = done;
        progress->total = total;
        return true;
    };
    const auto stopped = [](std::string message) { return json{{"stopped",message}}; };
    const auto cancelled = stopped("Cancelled. Your index is unchanged.");
    if (!tick("Scanning",0,0)) return cancelled;
    const auto version = vault.indexVersion();
    auto index = vault.loadIndex(pool);
    const auto who = reader();
    AuthorizedView view(*index, who);
    json report = json::array(), signature = json::array({version});
    std::vector<EmbeddedDocument> put;
    std::set<std::string> gone, keys;
    std::string token;
    if (batch) {
        if (!available(root)) return stopped("Folder disconnected. Reconnect and try again.");
        for (fs::recursive_directory_iterator it(root), end; it != end; ++it) {
            const auto path = it->path();
            if (linked(path)) it.disable_recursion_pending();
            else if (it->is_directory()) {
                if (!tick("Scanning",keys.size(),0)) return cancelled;
                continue;
            }
            keys.insert(folderName(path.lexically_relative(root)));
            if (!tick("Scanning",keys.size(),0)) return cancelled;
        }
    } else if (action != "list") {
        auto old = view.find(id);
        if (!old) throw Error("No such indexed document.");
        if (action == "verify") return verify(*old);
        if (action == "open" || action == "reveal") {
            if (verify(*old).at("state") != "matched") throw Error("Recheck the original.");
            launchFile((root / u8path(id)).make_preferred(),action == "reveal");
            return {{"ok",true}};
        }
        if (action == "reindex") keys.insert(id);
        else if (action == "remove") gone.insert(id);
        else throw Error("Unknown action.");
    }
    size_t staged = 0;
    for (const auto& key : keys) {
        if (!tick(preview ? "Comparing" : "Reading",report.size(),keys.size())) return cancelled;
        auto original = readOriginal(root,key);
        auto old = view.find(key);
        const bool same = old && record(*old).at("digest") == original.digest;
        signature.push_back({key,original.digest,original.state});
        json row{{"id",key},{"change",!old ? "new" : same ? "unchanged" : "changed"}};
        auto reject = [&](const std::string& reason) {
            bool unsupported = reason == "unsupported" || reason == "links are skipped";
            row["status"] = unsupported ? "unsupported" : "failed";
            row["state"] = unsupported ? "unsupported" :
                reason.find("contains no text") != std::string::npos ? "no extractable text" :
                reason.find("exceeds") != std::string::npos || reason.find("more data than allowed") != std::string::npos ||
                reason.find("too much text") != std::string::npos ? "too large" : "failed";
            row["reason"] = (reason == "unsupported" ? std::string("file type not supported") : reason) +
                (old ? ". Previous indexed copy kept." : "");
        };
        if (original.state != "ok") reject(original.state);
        else if (same) row["status"] = "unchanged";
        else if (staged + original.text.size() > (64u << 20)) reject("batch exceeds 64 MiB of new text, try a smaller folder");
        else {
            staged += original.text.size();
            row["status"] = old ? "updated" : "added";
            if (!preview) {
                Document doc;
                doc.title = doc.id = key;
                doc.text = std::move(original.text);
                doc.acl = {Level::Public, {"*"}, {}};
                doc.source = json{{"schema",1},{"relative",key},{"digest",original.digest},{"indexed",utcNow()}}.dump();
                try { put.push_back(embedDocument(std::move(doc),model,nullptr,&pool)); }
                catch (const Error&) { reject("could not index this text"); }
            }
        }
        if (!row.contains("state")) row["state"] = preview && !same ? "ready" : "indexed";
        report.push_back(std::move(row));
    }
    if (batch) {
        for (const auto& shard : view.shards())
            for (uint32_t i = 0; i < shard->docCount(); ++i) {
                auto key = shard->doc(i).id;
                if (!keys.contains(key))
                    report.push_back({{"id",key},{"status","missing"},{"change","missing"},{"state","indexed"},
                                      {"reason","Source missing. Indexed copy kept."}});
            }
        token = toHex(blake2b(signature.dump()));
        if (action == "apply" && token != id)
            return stopped("Files or index changed since preview. Refresh again before applying.");
        if (!available(root)) return stopped("Folder disconnected. Reconnect and try again.");
    }
    if (!tick("Saving",keys.size(),keys.size())) return cancelled;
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
    return {{"preview",preview ? token : ""},{"folder",folderName(root.filename())},{"items",items},{"report",report}};
}
}  // namespace vs
