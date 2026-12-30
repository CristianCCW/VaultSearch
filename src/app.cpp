#include "app.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <span>

#include "extract.hpp"
#include "json.hpp"
#include "serialize.hpp"
#include "text.hpp"

namespace fs = std::filesystem;
using nlohmann::json;

namespace vs {
namespace {

constexpr uintmax_t kMaxFileSize = 256 << 20;
constexpr size_t kImportPart = 2000;  // documents

void checkDocument(const Document& d) {
    auto printable = [](const std::string& s) {
        return std::none_of(s.begin(), s.end(), [](char c) { return static_cast<uint8_t>(c) < 0x20 || c == 0x7f; });
    };
    if (d.id.size() > kMaxIdBytes) throw Error("the path or document id is too long (" + std::to_string(d.id.size()) + " bytes, at most " + std::to_string(kMaxIdBytes) + ")");
    if (d.id.empty() || !printable(d.id)) throw Error("invalid document id");
    if (d.title.empty() || d.title.size() > 1000 || !printable(d.title)) throw Error("invalid title in " + d.id);
    if (d.summary.size() > 500 || !printable(d.summary)) throw Error("invalid summary in " + d.id);
    for (auto* s : {&d.id, &d.title, &d.source, &d.text, &d.summary})
        if (!uni::isValidUtf8(*s)) throw Error("text is not valid UTF-8 in " + d.id);
}

}  // namespace

std::vector<Document> loadJsonl(const fs::path& file) {
    std::string data = readTextFile(file);
    std::vector<Document> out;
    size_t lineNo = 0;
    for (size_t pos = 0; pos < data.size();) {
        size_t end = std::min(data.find('\n', pos), data.size());
        std::string_view line(data.data() + pos, end - pos);
        pos = end + 1;
        ++lineNo;
        if (line.find_first_not_of(" \t\r") == std::string_view::npos) continue;
        try {
            json j = json::parse(line);
            static const std::set<std::string> kKnown = {"id",   "title", "text",      "source", "classification",
                                                         "roles", "deny_roles", "summary"};
            for (auto& [k, v] : j.items())
                if (!kKnown.contains(k)) throw Error("unknown field \"" + k + "\"");
            Document d;
            d.id = j.at("id").get<std::string>();
            d.title = j.at("title").get<std::string>();
            d.text = j.at("text").get<std::string>();
            d.source = j.value("source", "");
            d.summary = j.value("summary", "");
            d.acl.level = parseLevel(j.at("classification").get<std::string>());
            d.acl.roles = j.at("roles").get<std::vector<std::string>>();
            d.acl.denyRoles = j.value("deny_roles", std::vector<std::string>{});
            checkDocument(d);
            out.push_back(std::move(d));
        } catch (const std::exception& e) {
            throw Error(file.string() + ":" + std::to_string(lineNo) + ": " + e.what());
        }
    }
    return out;
}

FolderImport loadFiles(const fs::path& path, const Acl& acl) {
    const auto utf8 = [](const fs::path& p) {
        const auto s = p.generic_u8string();
        return std::string(s.begin(), s.end());
    };
    fs::path root = fs::weakly_canonical(path);
    if (!root.has_filename() && root.has_relative_path()) root = root.parent_path();  // "folder/"
    if (!fs::exists(root)) throw Error("no such file or folder: " + path.string());
    FolderImport out;
    std::vector<fs::path> files;
    const fs::path folder = fs::is_directory(root) ? root : root.parent_path();
    if (folder == root) {
        std::vector<fs::path> open = {root};
        while (!open.empty()) {
            const fs::path here = std::move(open.back());
            open.pop_back();
            std::error_code ec;
            for (fs::directory_iterator it(here, ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code unknown;
                if (it->is_symlink(unknown)) continue;  // a link could point outside the folder
                if (it->is_directory(unknown)) open.push_back(it->path());
                else if (it->is_regular_file(unknown)) files.push_back(it->path());
            }
            if (ec) out.skipped.emplace_back(utf8(here.lexically_relative(folder.parent_path())) + "/", "the folder cannot be read");
        }
    } else {
        files.push_back(root);
    }
    for (const fs::path& file : files) {
        std::string ext = utf8(file.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c | 0x20) : c; });
        // The folder's own name is part of the id, so that hr/plan.pdf and legal/plan.pdf stay two documents.
        const std::string name = utf8(file.lexically_relative(folder.parent_path()));
        if (!canExtract(ext)) {
            ++out.otherKinds;
            continue;
        }
        try {
            if (fs::file_size(file) > kMaxFileSize) throw Error("the file is larger than 256 MB");
            Extracted content = extract(readFile(file), ext);
            Document d;
            d.id = name;
            d.title = content.title.empty() || content.title.size() > 1000 ? utf8(file.stem()) : std::move(content.title);
            d.source = "file import";
            d.text = std::move(content.text);
            d.acl = acl;
            checkDocument(d);
            out.docs.push_back(std::move(d));
        } catch (const std::bad_alloc&) {
            out.skipped.emplace_back(name, "there is not enough memory to read it");
        } catch (const std::exception& e) {
            out.skipped.emplace_back(name, e.what());
        }
    }
    std::sort(out.docs.begin(), out.docs.end(), [](auto& a, auto& b) { return a.id < b.id; });
    std::sort(out.skipped.begin(), out.skipped.end());
    return out;
}

FolderImport loadFiles(const std::vector<fs::path>& paths, const Acl& acl) {
    FolderImport out;
    std::map<std::string, Digest> seen;
    for (const fs::path& path : paths) {
        FolderImport more = loadFiles(path, acl);
        for (Document& d : more.docs) {
            const Digest text = blake2b(d.text);
            const auto [known, isNew] = seen.emplace(d.id, text);
            if (isNew) out.docs.push_back(std::move(d));
            else if (known->second != text) out.skipped.emplace_back(d.id, "another file in this import has the same folder and file name");
        }
        out.skipped.insert(out.skipped.end(), more.skipped.begin(), more.skipped.end());
        out.otherKinds += more.otherKinds;
    }
    return out;
}

std::vector<EmbeddedDocument> embedAll(std::vector<Document> docs, const Embedder& model, ThreadPool& pool,
                                       const Progress& progress, const VectorCache* cache) {
    std::vector<EmbeddedDocument> out(docs.size());
    std::mutex m;
    size_t done = 0;
    pool.parallelFor(docs.size(), [&](size_t i) {
        out[i] = embedDocument(std::move(docs[i]), model, cache, &pool);
        std::lock_guard lk(m);
        ++done;
        if (progress) progress(done, docs.size());
    });
    return out;
}

IngestResult ingest(Vault& vault, const Embedder& model, ThreadPool& pool, std::vector<Document> docs,
                    const Progress& progress, const VectorCache* cache) {
    Policy policy = vault.loadPolicy();
    std::set<std::string> ids;
    for (auto& d : docs) {
        if (!ids.insert(d.id).second) throw Error("document id appears twice: " + d.id);
        try {
            policy.validate(d.acl);
        } catch (const Error& e) {
            throw Error(d.id + ": " + e.what());
        }
    }
    IngestResult res;
    const auto sameText = [](const Document& x, const Document& y) {
        return x.title == y.title && x.text == y.text && x.summary == y.summary;
    };
    const auto fingerprint = [](const std::optional<EmbeddedDocument>& e) -> Digest {
        if (!e) return {};
        const Document& d = e->doc;
        ByteWriter w;
        for (auto* s : {&d.title, &d.text, &d.summary, &d.source}) w.str(*s);
        w.put(static_cast<uint8_t>(d.acl.level));
        for (auto* roles : {&d.acl.roles, &d.acl.denyRoles}) {
            w.put(static_cast<uint32_t>(roles->size()));
            for (auto& r : *roles) w.str(r);
        }
        return blake2b(w.take());
    };
    std::map<std::string, Digest> before;  // the documents to replace, as they were when the import began
    // Computing vectors takes most of the time and happens before the vault is locked: a long
    // import must not hold up someone who is taking rights away from a user.
    std::map<std::string, EmbeddedDocument> ready;
    const auto prepare = [&](const Index& now, std::span<const Document> part, const Progress& show) {
        std::vector<Document> todo;
        for (auto& d : part) {
            const auto old = now.extract(d.id);
            if (!old || !sameText(old->doc, d)) todo.push_back(d);
        }
        ready.clear();
        for (auto& e : embedAll(std::move(todo), model, pool, show, cache)) {
            std::string id = e.doc.id;
            ready.emplace(std::move(id), std::move(e));
            ++res.embedded;
        }
    };
    const auto store = [&](std::span<const Document> part, size_t unchanged, const Progress& show) {
        IngestResult r;
        vault.updateIndex(pool, [&](const Index& old) -> std::shared_ptr<const Index> {
            const bool sameModel = old.modelDigest() == model.digest();
            r.unchanged = unchanged;
            std::vector<EmbeddedDocument> put;
            std::vector<Document> todo;
            std::vector<std::string> changed;
            for (auto& d : part) {
                auto now = old.extract(d.id);
                const bool known = now && sameModel && sameText(now->doc, d);
                if (known && now->doc.acl == d.acl && now->doc.source == d.source) {
                    ++r.unchanged;
                    continue;
                }
                // Someone removed the document or changed its rights since. An older import must not undo that.
                if (fingerprint(now) != before.at(d.id)) {
                    r.conflicts.push_back(d.id);
                    continue;
                }
                ++(now ? r.updated : r.added);
                changed.push_back(d.id);
                if (known) {
                    now->doc = d;
                    put.push_back(std::move(*now));
                } else if (const auto it = ready.find(d.id); it != ready.end()) {
                    put.push_back(std::move(it->second));
                } else {
                    todo.push_back(d);
                }
            }
            const std::set<std::string> replaced(changed.begin(), changed.end());
            if (!sameModel)  // a new model invalidates every stored vector
                for (auto& e : old.exportAll())
                    if (!replaced.contains(e.doc.id)) todo.push_back(std::move(e.doc));
            res.embedded += todo.size();
            for (auto& e : embedAll(std::move(todo), model, pool, show, cache)) put.push_back(std::move(e));
            json detail = {{"added", r.added}, {"updated", r.updated}, {"unchanged", r.unchanged}};
            size_t bytes = 0;  // an audit record has a limited size
            for (auto& id : changed) bytes += id.size();
            if (bytes <= 200'000) detail["ids"] = changed;
            auto next = sameModel ? old.with(std::move(put), {}, pool) : Index::build(std::move(put), model.dim(), model.digest(), pool);
            vault.audit().append("operator", "index.ingest", detail.dump());
            return next;
        });
        res.added += r.added;
        res.updated += r.updated;
        res.unchanged += r.unchanged;
        res.conflicts.insert(res.conflicts.end(), r.conflicts.begin(), r.conflicts.end());
    };

    for (auto& d : docs) d.acl.normalize();
    auto index = vault.loadIndex(pool);
    for (auto& d : docs) before[d.id] = fingerprint(index->extract(d.id));
    if (index->modelDigest() != model.digest()) {
        store(docs, 0, progress);
        return res;
    }
    std::vector<Document> changed;
    size_t unchanged = 0;
    for (auto& d : docs) {
        const auto now = index->extract(d.id);
        if (now && sameText(now->doc, d) && now->doc.acl == d.acl && now->doc.source == d.source) ++unchanged;
        else changed.push_back(std::move(d));
    }
    // Stored in parts, so that an import that is interrupted can go on where it stopped.
    const std::span<const Document> all(changed);
    size_t begin = 0;
    do {
        const auto part = all.subspan(begin, std::min(kImportPart, all.size() - begin));
        const Progress show = !progress ? progress : [&](size_t done, size_t) { progress(begin + done, all.size()); };
        if (begin > 0) index = vault.loadIndex(pool);
        prepare(*index, part, show);
        store(part, begin == 0 ? unchanged : 0, show);
        begin += part.size();
    } while (begin < all.size());
    return res;
}

const std::vector<DemoUser>& demoUsers() {
    static const std::vector<DemoUser> kUsers = {
        {"sam.okafor", "Sam Okafor", "Contractor", Level::Internal, {"contractor"}},
        {"lena.fischer", "Lena Fischer", "Software engineer", Level::Confidential, {"engineering"}},
        {"omar.haddad", "Omar Haddad", "HR partner", Level::Confidential, {"hr"}},
        {"priya.nair", "Priya Nair", "Finance manager", Level::Confidential, {"finance"}},
        {"maya.chen", "Maya Chen", "Security lead", Level::Secret, {"security-lead"}},
        {"victoria.reyes", "Victoria Reyes", "Executive", Level::Secret, {"executive"}},
        {"alex.kim", "Alex Kim", "Auditor", Level::Internal, {"employee", "auditor"}},
    };
    return kUsers;
}

void addDemoPolicy(Policy& p) {
    p.addRole("contractor");
    p.addRole("employee");
    for (const char* r : {"engineering", "hr", "finance", "legal", "security", "executive"}) p.addRole(r, {"employee"});
    p.addRole("hr-lead", {"hr"});
    p.addRole("security-lead", {"security"});
    for (auto& u : demoUsers()) p.addUser(u.name, u.display, kDemoPassword, u.clearance, u.roles);
}

IngestResult createDemoVault(const std::filesystem::path& dir, const std::filesystem::path& data, const Embedder& model, ThreadPool& pool,
                             const Progress& progress, const KdfParams& kdf) {
    Vault::create(dir, kDemoPassphrase, model.digest(), model.dim(), kdf);
    Vault v(dir, kDemoPassphrase);
    v.updatePolicy(addDemoPolicy);
    auto docs = loadJsonl(data / "nist" / "nist.jsonl");
    auto internal = loadJsonl(data / "internal" / "internal.jsonl");
    docs.insert(docs.end(), std::make_move_iterator(internal.begin()), std::make_move_iterator(internal.end()));
    // Without matching precomputed vectors this is only slower: the model runs instead.
    std::optional<VectorCache> cache;
    try {
        cache = VectorCache::load(data / "demo.vectors", model);
    } catch (const Error&) {
    }
    return ingest(v, model, pool, std::move(docs), progress, cache ? &*cache : nullptr);
}

}  // namespace vs
