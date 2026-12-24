#include "app.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>

#include "json.hpp"
#include "text.hpp"

namespace fs = std::filesystem;
using nlohmann::json;

namespace vs {
namespace {

void checkDocument(const Document& d) {
    auto printable = [](const std::string& s) {
        return std::none_of(s.begin(), s.end(), [](char c) { return static_cast<uint8_t>(c) < 0x20 || c == 0x7f; });
    };
    if (d.id.empty() || d.id.size() > 256 || !printable(d.id)) throw Error("invalid document id");
    if (d.title.empty() || d.title.size() > 1000 || !printable(d.title)) throw Error("invalid title in " + d.id);
    for (auto* s : {&d.id, &d.title, &d.source, &d.text})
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
                                                         "roles", "deny_roles"};
            for (auto& [k, v] : j.items())
                if (!kKnown.contains(k)) throw Error("unknown field \"" + k + "\"");
            Document d;
            d.id = j.at("id").get<std::string>();
            d.title = j.at("title").get<std::string>();
            d.text = j.at("text").get<std::string>();
            d.source = j.value("source", "");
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

std::vector<Document> loadTextDirectory(const fs::path& dir, const Acl& acl) {
    std::vector<Document> out;
    for (auto& e : fs::recursive_directory_iterator(dir)) {
        if (e.is_symlink() || !e.is_regular_file()) continue;  // a link could point outside the folder
        auto ext = e.path().extension();
        if (ext != ".txt" && ext != ".md") continue;
        Document d;
        auto rel = fs::relative(e.path(), dir).generic_u8string();
        auto stem = e.path().stem().u8string();
        d.id = std::string(rel.begin(), rel.end());
        d.title = std::string(stem.begin(), stem.end());
        d.source = "file import";
        d.text = readTextFile(e.path());
        d.acl = acl;
        checkDocument(d);
        out.push_back(std::move(d));
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.id < b.id; });
    return out;
}

std::vector<EmbeddedDocument> embedAll(std::vector<Document> docs, const Embedder& model, ThreadPool& pool,
                                       const Progress& progress, const VectorCache* cache) {
    std::vector<EmbeddedDocument> out(docs.size());
    std::mutex m;
    size_t done = 0;
    pool.parallelFor(docs.size(), [&](size_t i) {
        out[i] = embedDocument(std::move(docs[i]), model, cache);
        std::lock_guard lk(m);
        ++done;
        if (progress) progress(done, docs.size());
    });
    return out;
}

IngestResult ingest(Vault& vault, const Embedder& model, ThreadPool& pool, std::vector<Document> docs,
                    const Progress& progress, const VectorCache* cache) {
    Policy policy = vault.loadPolicy();
    std::set<std::string_view> ids;
    for (auto& d : docs) {
        if (!ids.insert(d.id).second) throw Error("document id appears twice: " + d.id);
        try {
            policy.validate(d.acl);
        } catch (const Error& e) {
            throw Error(d.id + ": " + e.what());
        }
    }
    IngestResult res;
    vault.updateIndex(pool, [&](const Index& old) {
        std::map<std::string, EmbeddedDocument> all;
        for (auto& e : old.exportAll()) {
            std::string id = e.doc.id;
            all.emplace(std::move(id), std::move(e));
        }
        const bool sameModel = old.modelDigest() == model.digest();
        std::vector<Document> todo;
        std::vector<std::string> changed;
        for (auto& d : docs) {
            d.acl.normalize();
            auto it = all.find(d.id);
            bool exists = it != all.end();
            bool sameText = exists && sameModel && it->second.doc.title == d.title && it->second.doc.text == d.text;
            if (sameText && it->second.doc.acl == d.acl && it->second.doc.source == d.source) {
                ++res.unchanged;
                continue;
            }
            ++(exists ? res.updated : res.added);
            changed.push_back(d.id);
            if (sameText) it->second.doc = d;
            else todo.push_back(d);
        }
        if (!sameModel)  // a new model invalidates every stored vector
            for (auto& [id, e] : all)
                if (!ids.contains(id)) todo.push_back(e.doc);
        res.embedded = todo.size();
        for (auto& e : embedAll(std::move(todo), model, pool, progress, cache)) {
            std::string id = e.doc.id;
            all.insert_or_assign(std::move(id), std::move(e));
        }
        std::vector<EmbeddedDocument> next;
        next.reserve(all.size());
        for (auto& [id, e] : all) next.push_back(std::move(e));
        json detail = {{"added", res.added}, {"updated", res.updated}, {"unchanged", res.unchanged}};
        if (changed.size() <= 1000) detail["ids"] = changed;
        auto index = Index::build(std::move(next), model.dim(), model.digest(), pool);
        vault.audit().append("operator", "index.ingest", detail.dump());
        return index;
    });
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

}  // namespace vs
