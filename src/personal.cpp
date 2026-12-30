#include "personal.hpp"
#include "text.hpp"
#include "extract.hpp"
#include <fstream>
#include <cstdio>
#include <algorithm>
#include <atomic>
#include <optional>
#include <chrono>
#include <set>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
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

bool PersonalLibrary::exists(const fs::path& dir) { return fs::exists(dir / "vault.json"); }

std::shared_ptr<Vault> PersonalLibrary::open(const fs::path& dir, const std::string& passphrase, const Embedder& model, bool create) {
    if (create && !exists(dir)) {
        // The header is written last. A folder without one was left by an interrupted setup and holds no
        // documents. It is set aside rather than deleted, because otherwise setup could never succeed.
        if (fs::exists(dir) && !fs::is_empty(dir)) {
            std::array<uint8_t, 4> tag{};
            randomBytes(tag);
            auto aside = dir;
            aside += ".incomplete-" + toHex(tag);
            fs::rename(dir, aside);
        }
        Vault::create(dir, passphrase, model.digest(), model.dim());
    }
    auto vault = std::make_shared<Vault>(dir, passphrase);
    if (!vault->loadPolicy().userNames().empty()) throw Error("Personal libraries cannot contain user accounts.");
    return vault;
}

std::vector<uint64_t> PersonalLibrary::outline(std::string_view text) {
    std::vector<uint64_t> out;
    uint64_t last = 0;
    for (const Term& t : analyze(text.substr(0, 32768))) {
        uint64_t h = 14695981039346656037u;
        for (char c : t.text) h = (h ^ static_cast<uint8_t>(c)) * 1099511628211u;
        if (last) out.push_back(last * 31 + h);
        last = h;
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

double PersonalLibrary::resemblance(const std::vector<uint64_t>& a, const std::vector<uint64_t>& b) {
    if (a.size() < 6 || b.size() < 6) return 0;  // too little text to tell
    size_t same = 0;
    for (size_t i = 0, k = 0; i < a.size() && k < b.size();) {
        if (a[i] == b[k]) ++same, ++i, ++k;
        else if (a[i] < b[k]) ++i;
        else ++k;
    }
    return static_cast<double>(same) / static_cast<double>(a.size() + b.size() - same);
}

bool PersonalLibrary::versionNames(const std::string& a, const std::string& b) {
    static const std::set<std::string> kMarks = {"v", "ver", "version", "final", "draft", "copy", "old", "new", "rev", "revision", "latest", "updated", "of"};
    const auto base = [](const std::string& id) {
        const auto slash = id.rfind('/');
        auto name = id.substr(slash == std::string::npos ? 0 : slash + 1);
        if (const auto dot = name.rfind('.'); dot != std::string::npos) name.resize(dot);
        std::string out, word;
        for (char c : name + " ") {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
            if ((c >= 'a' && c <= 'z') || static_cast<uint8_t>(c) >= 0x80) { word += c; continue; }
            if (!word.empty() && !kMarks.contains(word)) out += word + " ";
            word.clear();
        }
        return out;
    };
    const auto left = base(a);
    return !left.empty() && left == base(b);
}

fs::path PersonalLibrary::pickFolder() {
#ifdef _WIN32
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) throw Error("Cannot initialize the Windows picker.");
    struct Cleanup { ~Cleanup() { CoUninitialize(); } } cleanup;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        throw Error("Cannot open the Windows folder picker.");
    struct Release { IUnknown* p; ~Release() { if (p) p->Release(); } } owned{dialog};
    DWORD flags = 0;
    dialog->GetOptions(&flags);
    dialog->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT);
    dialog->SetTitle(L"VaultSearch: choose the folder to search (subfolders are included)");
    dialog->SetOkButtonLabel(L"Use this folder");
    const HRESULT chosen = dialog->Show(nullptr);
    if (chosen == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
    IShellItem* item = nullptr;
    if (FAILED(chosen) || FAILED(dialog->GetResult(&item))) throw Error("Cannot read the chosen folder.");
    Release ownedItem{item};
    PWSTR name = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) throw Error("Choose a folder on this computer.");
    fs::path path = name;
    CoTaskMemFree(name);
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
// Raised when a kind of file is read better than before, so that a refresh reads the unchanged ones again.
// 2: PDF with page numbers, Word with tables, notes and headers
int readerOf(const std::string& ext) { return ext == ".pdf" || ext == ".docx" ? 2 : 1; }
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
    std::string state, digest, text, modified = {};
};
std::string modifiedTime(const fs::path& file) {
    std::error_code ec;
    const auto stamp = fs::last_write_time(file, ec);
    if (ec) return {};
    const auto age = std::chrono::duration_cast<std::chrono::seconds>(fs::file_time_type::clock::now() - stamp);
    return utcTime(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now() - age));
}
Original readOriginal(const fs::path& root, const std::string& id) {
    if (id.empty() || id.find_first_of("\\:") != std::string::npos || id.find('\0') != std::string::npos ||
        id.size() > 1000 || !uni::isValidUtf8(id)) return {"invalid path", {}, {}};
    try {
        const auto name = u8path(id);
        if (name.has_root_path() || PersonalLibrary::folderName(name) != id) return {"invalid path",{},{}};
        if (!available(root)) return {"folder unavailable",{},{}};
        auto file = root;
        for (const auto& part : name) {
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
            return {"ok",digest,std::move(text),modifiedTime(file)};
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
        // One folder that cannot be opened is reported and does not stop the others.
        std::vector<fs::path> folders{root};
        while (!folders.empty()) {
            const auto here = std::move(folders.back());
            folders.pop_back();
            std::error_code ec;
            for (fs::directory_iterator it(here,ec), end; !ec && it != end; it.increment(ec)) {
                const auto path = it->path();
                std::error_code kind;
                if (!linked(path) && fs::is_directory(path,kind)) folders.push_back(path);
                else keys.insert(folderName(path.lexically_relative(root)));
                if (!tick("Scanning",keys.size(),0)) return cancelled;
            }
            if (ec) {
                if (here == root) return stopped("Folder disconnected. Reconnect and try again.");
                report.push_back({{"id",folderName(here.lexically_relative(root)) + "/"},{"change","skipped"},{"status","failed"},
                                  {"state","failed"},{"reason","cannot open this folder, check access"}});
            }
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
    size_t staged = 0, seen = 0, waiting = 0;
    const auto reject = [](json& row, const std::string& reason, bool kept) {
        bool unsupported = reason == "unsupported" || reason == "links are skipped";
        row["status"] = unsupported ? "unsupported" : "failed";
        row["state"] = unsupported ? "unsupported" :
            reason.find("contains no text") != std::string::npos ? "no extractable text" :
            reason.find("exceeds") != std::string::npos || reason.find("more data than allowed") != std::string::npos ||
            reason.find("too much text") != std::string::npos ? "too large" : "failed";
        row["reason"] = (reason == "unsupported" ? std::string("file type not supported") : reason) +
            (kept ? ". Previous indexed copy kept." : "");
    };
    // Vectors take nearly all the time of an import, so files are embedded side by side in groups.
    struct Pending {
        Document doc;
        size_t row;
        bool kept;
    };
    std::vector<Pending> todo;
    const auto embedWaiting = [&] {
        std::vector<std::optional<EmbeddedDocument>> made(todo.size());
        std::atomic<bool> go{true};
        std::atomic<size_t> ready{0};
        const size_t before = seen - todo.size();
        pool.parallelFor(todo.size(), [&](size_t i) {
            if (!go) return;
            try { made[i] = embedDocument(std::move(todo[i].doc),model,nullptr,&pool); }
            catch (const Error&) { /* reported below */ }
            if (!tick("Reading",before + ++ready,keys.size())) go = false;
        });
        for (size_t i = 0; go && i < made.size(); ++i) {
            if (made[i]) put.push_back(std::move(*made[i]));
            else reject(report[todo[i].row],"could not index this text",todo[i].kept);
        }
        todo.clear();
        waiting = 0;
        return go.load();
    };
    for (const auto& key : keys) {
        if (!tick(preview ? "Comparing" : "Reading",seen - todo.size(),keys.size())) return cancelled;
        ++seen;
        auto original = readOriginal(root,key);
        auto old = view.find(key);
        const int reader = readerOf(extension(u8path(key)));
        const bool intact = old && record(*old).at("digest") == original.digest;
        const bool same = intact && record(*old).value("reader", 1) >= reader;
        signature.push_back({key,original.digest,original.state});
        json row{{"id",key},{"change",!old ? "new" : same ? "unchanged" : intact ? "read again" : "changed"}};
        if (original.state != "ok") reject(row,original.state,!!old);
        else if (same) row["status"] = "unchanged";
        else if (staged + original.text.size() > (64u << 20)) reject(row,"batch exceeds 64 MiB of new text, try a smaller folder",!!old);
        else {
            staged += original.text.size();
            row["status"] = old ? "updated" : "added";
            if (!preview) {
                Document doc;
                doc.title = doc.id = key;
                doc.text = std::move(original.text);
                doc.acl = {Level::Public, {"*"}, {}};
                doc.source = json{{"schema",1},{"relative",key},{"digest",original.digest},{"indexed",utcNow()},{"modified",original.modified},{"reader",reader}}.dump();
                waiting += doc.text.size();
                todo.push_back({std::move(doc),report.size(),!!old});
            }
        }
        if (!row.contains("state")) row["state"] = preview && !same ? "ready" : "indexed";
        report.push_back(std::move(row));
        if ((todo.size() >= 96 || waiting > (4u << 20)) && !embedWaiting()) return cancelled;
    }
    if (!todo.empty() && !embedWaiting()) return cancelled;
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
