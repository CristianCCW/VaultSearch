// Command-line entry point.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <map>

#include "app.hpp"
#include "mcp.hpp"
#include "personal.hpp"
#include "json.hpp"

namespace fs = std::filesystem;
using namespace vs;

namespace {

constexpr const char* kUsage = R"(VaultSearch - offline, permission-aware semantic search

Try it:
  vaultsearch personal [FOLDER] [--open]   search one folder of your own files (asks for it on Windows)
  vaultsearch demo [--port N] [--open]     sample documents and people; --open starts your browser

Set up a vault (operator):
  vaultsearch init
  vaultsearch role add NAME [--includes a,b]
  vaultsearch user add NAME --clearance LEVEL --roles a,b [--display "Full Name"]
  vaultsearch user set NAME [--clearance LEVEL] [--roles a,b]
  vaultsearch user passwd|disable|enable|remove NAME
  vaultsearch user token NAME [--days N] [--label TEXT]    lets an AI assistant search as this person
  vaultsearch user revoke NAME                             ends all tokens of this person
  vaultsearch policy
  vaultsearch ingest FILE.jsonl...
  vaultsearch import PATH... --level LEVEL --roles a,b [--deny c,d]    files or folders: PDF, Word, Excel,
                                           PowerPoint, CSV, HTML, .txt and .md
  vaultsearch remove DOCUMENT-ID...
  vaultsearch stats
  vaultsearch passphrase                   change the vault passphrase

Use it:
  vaultsearch serve [--port N] [--open] [--allow-host NAME] [--secure-cookie]
  vaultsearch search --as USER "question" [--mode hybrid|keyword|semantic] [--limit N] [--json]
  vaultsearch show --as USER DOCUMENT-ID
  vaultsearch mcp --as USER                for an AI assistant on this computer (Model Context Protocol)

Check it:
  vaultsearch audit verify|show
  vaultsearch audit accept-restore         go on after restoring a backup of the vault on purpose
  vaultsearch eval [FILE] [--sweep]        search quality on the demo vault
  vaultsearch leaks [FILE]                 do hidden documents influence answers? Compares with a usual design
  vaultsearch beir DIR... [--runs DIR] [--min X]    search quality on public benchmarks
  vaultsearch squad FILE [--json FILE]     finding answers in a text, and noticing that there is none
  vaultsearch bench [--rules] [--max-docs N] [--json FILE]       --rules: the cost of many access rules

Options for every command:
  --vault DIR      vault directory (default: ./vault)
  --model PATH     embedding model file or folder (default: all of models/, near the program or here)
  --threads N      worker threads (default: all cores)

The passphrase is read from VAULTSEARCH_PASSPHRASE, or asked for. "search" and "show" are
operator tools: whoever holds the passphrase can act as any user, and each use is audited.
)";

struct Args {
    std::vector<std::string> words;
    std::map<std::string, std::string> options;

    explicit Args(const std::vector<std::string>& argv) {
        static const std::set<std::string> kFlags = {"--open", "--sweep", "--secure-cookie", "--json", "--rules", "--help", "--version"};
        static const std::set<std::string> kValues = {"--vault", "--model",   "--threads", "--port",  "--allow-host",
                                                      "--as",    "--mode",    "--limit",   "--roles", "--clearance", "--days", "--label",
                                                      "--level", "--display", "--deny",    "--includes", "--max-docs", "--runs", "--min"};
        bool raw = false;
        for (size_t i = 1; i < argv.size(); ++i) {
            const std::string& a = argv[i];
            if (raw || !a.starts_with("--")) {
                words.push_back(a);
            } else if (a == "--") {
                raw = true;
            } else if (kValues.contains(a) || (a == "--json" && !words.empty() && (words[0] == "bench" || words[0] == "squad"))) {
                if (i + 1 == argv.size()) throw Error(a + " needs a value");
                options[a] = argv[++i];
            } else if (kFlags.contains(a)) {
                options[a] = "";
            } else {
                throw Error("unknown option " + a);
            }
        }
    }
    bool has(const std::string& k) const { return options.contains(k); }
    std::string get(const std::string& k, const std::string& fallback = "") const {
        auto it = options.find(k);
        return it == options.end() ? fallback : it->second;
    }
    std::string need(const std::string& k) const {
        if (!has(k)) throw Error("missing " + k);
        return get(k);
    }
    size_t number(const std::string& k, size_t fallback, size_t lo, size_t hi) const {
        if (!has(k)) return fallback;
        const std::string s = get(k);
        size_t v = 0;
        bool ok = !s.empty() && s.size() < 10 && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
        if (ok) v = std::stoul(s);
        if (!ok || v < lo || v > hi) throw Error(k + " must be between " + std::to_string(lo) + " and " + std::to_string(hi));
        return v;
    }
    const std::string& word(size_t i, const char* what) const {
        if (i >= words.size()) throw Error(std::string("missing ") + what + " (see vaultsearch --help)");
        return words[i];
    }
    void atMost(size_t n) const {  // a forgotten word must not look as if it had been obeyed
        if (words.size() > n) throw Error("unexpected \"" + words[n] + "\" (see vaultsearch --help)");
    }
};

std::vector<std::string> list(const std::string& s) {
    std::vector<std::string> out;
    for (size_t i = 0; i <= s.size();) {
        size_t e = std::min(s.find(',', i), s.size());
        size_t b = i, t = e;
        while (b < t && s[b] == ' ') ++b;
        while (t > b && s[t - 1] == ' ') --t;
        if (b < t) out.push_back(s.substr(b, t - b));
        i = e + 1;
    }
    return out;
}

fs::path gProgram;

fs::path resource(const fs::path& rel) {
    std::vector<fs::path> roots = {fs::current_path()};
    std::error_code ec;
    fs::path exe = fs::weakly_canonical(gProgram, ec);
    if (!ec && exe.has_parent_path())
        for (fs::path d = exe.parent_path(); roots.size() < 5 && d != d.parent_path(); d = d.parent_path()) roots.push_back(d);
    for (auto& r : roots)
        if (fs::exists(r / rel)) return r / rel;
    throw Error("cannot find " + rel.generic_string() + "; run from the VaultSearch folder");
}

std::shared_ptr<const Embedder> loadModel(const Args& a) {
    return std::make_shared<const Embedder>(a.has("--model") ? u8path(a.get("--model")) : resource("models"));
}

std::string newPassphrase() {
    std::string p = promptHidden("New vault passphrase (at least " + std::to_string(Policy::kMinPassword) + " characters): ");
    if (promptHidden("Repeat it: ") != p) throw Error("the passphrases differ");
    return p;
}

std::string passphrase(bool create = false) {
    if (auto env = envVar("VAULTSEARCH_PASSPHRASE")) return *env;
    std::string p = create ? newPassphrase() : promptHidden("Vault passphrase: ");
    return p;
}

std::string newPassword(const std::string& user) {
    std::string p = promptHidden("Password for " + user + " (at least " + std::to_string(Policy::kMinPassword) + " characters): ");
    if (promptHidden("Repeat it: ") != p) throw Error("the passwords differ");
    return p;
}

Progress progressLine() {
    auto last = std::make_shared<std::chrono::steady_clock::time_point>();
    return [last](size_t done, size_t total) {
        auto now = std::chrono::steady_clock::now();
        if (done != total && now - *last < std::chrono::milliseconds(200)) return;
        *last = now;
        std::fprintf(stderr, "\rReading documents: %zu of %zu%s", done, total, done == total ? "\n" : "");
        std::fflush(stderr);
    };
}

void report(const IngestResult& r) {
    std::printf("%zu added, %zu updated, %zu unchanged.\n", r.added, r.updated, r.unchanged);
    if (r.conflicts.empty()) return;
    std::printf("%zu left alone, because someone changed or removed them during this import:\n", r.conflicts.size());
    for (auto& id : r.conflicts) std::printf("  %s\n", forTerminal(id).c_str());
}

// JSON for people and programs: control characters that JSON allows are escaped too, because
// a terminal could obey them.
std::string plainJson(const std::string& j) {
    std::string out;
    const auto escape = [&](uint8_t c) {
        char code[8];
        std::snprintf(code, sizeof code, "\\u%04x", c);
        out += code;
    };
    for (size_t i = 0; i < j.size(); ++i) {
        const auto c = static_cast<uint8_t>(j[i]), next = i + 1 < j.size() ? static_cast<uint8_t>(j[i + 1]) : uint8_t{0};
        if (c == 0x7f) escape(c);
        else if (c == 0xC2 && next >= 0x80 && next < 0xA0) escape(next), ++i;
        else out += j[i];
    }
    return out;
}

void printHits(const std::vector<Hit>& hits, bool weak, bool asJson) {
    if (asJson) {
        nlohmann::ordered_json out = nlohmann::ordered_json::array();
        for (auto& h : hits)
            out.push_back({{"id", h.id}, {"title", h.title}, {"source", h.source}, {"classification", levelName(h.level)},
                           {"score", h.score}, {"coverage", h.coverage}, {"semantic", h.semantic}, {"summary", h.summary}, {"snippet", h.snippet},
                           {"pages", h.pages.first ? nlohmann::ordered_json{h.pages.first, h.pages.last} : nlohmann::ordered_json()},
                           {"place", h.place}});
        std::cout << plainJson(out.dump(2)) << "\n";
        return;
    }
    if (hits.empty()) std::cout << "No matching documents.\n";
    else if (weak) std::cout << "No strong match. These are the closest documents.\n\n";
    size_t n = 0;
    for (auto& h : hits) {
        std::printf("%2zu. %s  [%s]\n", ++n, forTerminal(h.title).c_str(), levelName(h.level));
        const std::string page = h.place.empty() ? "" : " | " + forTerminal(h.place);
        std::printf("    %s%s | %s | score %.3f (keywords %.2f, meaning %.2f)\n", forTerminal(h.id).c_str(), page.c_str(),
                    forTerminal(h.source).c_str(), h.score, h.coverage, h.semantic);
        if (!h.summary.empty()) std::printf("    In plain words: %s\n", forTerminal(h.summary).c_str());
        std::string text = forTerminal(h.snippet);
        std::replace(text.begin(), text.end(), '\n', ' ');
        std::printf("    %s\n\n", text.c_str());
    }
}

void serveUntilStopped(Vault& vault, const std::shared_ptr<const Embedder>& model, ThreadPool& pool, const Args& a, bool demo) {
    ServerOptions opt;
    opt.port = static_cast<int>(a.number("--port", 8080, 1, 65535));
    opt.demo = demo;
    opt.secureCookie = a.has("--secure-cookie");
    if (a.has("--allow-host")) opt.allowedHosts = list(a.get("--allow-host"));
    opt.anyPortIfBusy = demo && !a.has("--port");
    opt.onReady = [demo, open = a.has("--open")](int port) {
        std::printf("VaultSearch is ready at http://localhost:%d  (Ctrl+C stops it)\n", port);
        if (demo) std::printf("Pick a demo person on the sign-in page. Everyone's password is: %s\n", kDemoPassword);
        std::fflush(stdout);
        if (open) openInBrowser("http://localhost:" + std::to_string(port) + "/");
    };
    serve(vault, model, pool, opt);
}

// One message in each line of the standard input, and nothing but answers on the standard output.
void answerAssistant(Vault& vault, const std::shared_ptr<const Embedder>& model, ThreadPool& pool, const std::string& name) {
    std::string policyVersion, indexVersion;
    std::shared_ptr<const Policy> policy;
    std::shared_ptr<const SearchEngine> engine;
    const auto open = [&] {
        if (const std::string now = vault.policyVersion(); now != policyVersion) {
            policy = std::make_shared<const Policy>(vault.loadPolicy());
            policyVersion = now;
        }
        if (const std::string now = vault.indexVersion(); now != indexVersion) {
            engine = std::make_shared<const SearchEngine>(model, vault.loadIndex(pool), pool);
            indexVersion = now;
        }
        return Mcp::Caller{policy->actAs(name), engine};
    };
    const auto log = [&](const AccessContext& who, const char* action, nlohmann::json detail) {
        detail["as"] = who.user();
        vault.audit().append("operator", action, detail.dump());
    };
    open();  // problems show at once, not at the first question
    std::cerr << "VaultSearch answers an assistant with the rights of " << name << ".\n";
    Mcp mcp;
    for (std::string line; std::getline(std::cin, line);) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        const std::string answer = mcp.answer(line, open, log).message;
        if (!answer.empty()) std::cout << answer << '\n' << std::flush;
    }
}

// False for a demo vault from another version or model. Anything else that is wrong with it,
// such as tampering, stays an error: showing those errors is part of the demonstration.
bool demoIsCurrent(const fs::path& dir, const Embedder& model, ThreadPool& pool) {
    auto header = nlohmann::json::parse(readTextFile(dir / "vault.json"), nullptr, false);
    if (header.is_object() && header.value("format", 0) < Vault::kFormat) return false;
    const auto index = Vault(dir, kDemoPassphrase).loadIndex(pool);
    const auto sample = index->extract("NIST-800-53:AC-2");  // vaults of earlier versions have no summaries
    return index->modelDigest() == model.digest() && (!sample || !sample->doc.summary.empty());
}

int run(const Args& a) {
    if (a.has("--version")) {
        std::cout << "VaultSearch " VS_VERSION "\n";
        return 0;
    }
    if (a.words.empty() || a.has("--help") || a.words[0] == "help") {
        std::cout << kUsage;
        return a.words.empty() && !a.has("--help") ? 2 : 0;
    }
    const std::string& cmd = a.words[0];
    const size_t cores = std::max(1u, std::thread::hardware_concurrency());
    // A desktop program leaves two threads for whatever else the person is doing.
    const size_t usual = cmd == "personal" && cores > 3 ? cores - 2 : cores;
    ThreadPool pool(static_cast<unsigned>(a.number("--threads", usual, 1, 256)));

    if (cmd == "bench" && a.has("--rules"))
        return runRulesBench(a.number("--max-docs", 100000, 100, 5000000), u8path(a.get("--json")));
    if (cmd == "bench")
        return runBench(loadModel(a), a.number("--max-docs", 200000, 10000, 5000000), u8path(a.get("--json")));

    if (cmd == "beir") {
        a.word(1, "folder made by tools/fetch_beir.py");
        const auto model = loadModel(a);
        int failed = 0;
        for (size_t i = 1; i < a.words.size(); ++i)
            failed |= runBeir(model, pool, u8path(a.words[i]), u8path(a.get("--runs")), std::stod(a.get("--min", "0")), progressLine());
        return failed;
    }

    if (cmd == "squad") return runSquad(*loadModel(a), pool, u8path(a.word(1, "file dev-v2.0.json")), u8path(a.get("--json")));

    if (cmd == "pack-glossary") {  // developer tool: refreshes models/glossary.vectors
        const fs::path file = resource("models") / kGlossaryFile;
        fs::remove(Glossary::vectorsOf(file));
        Glossary::pack(file, *loadModel(a));
        return 0;
    }

    if (cmd == "pack-vectors") {  // developer tool: refreshes data/demo.vectors
        auto model = loadModel(a);
        std::vector<Document> docs;
        for (const char* f : {"data/nist/nist.jsonl", "data/internal/internal.jsonl"})
            for (auto& d : loadJsonl(resource(f))) docs.push_back(std::move(d));
        VectorCache vectors;
        for (auto& e : embedAll(std::move(docs), *model, pool, progressLine())) vectors.add(e, *model);
        vectors.save(u8path(a.word(1, "output file")), *model);
        return 0;
    }

    if (cmd == "personal") {
        a.atMost(2);
        auto folder = a.words.size() == 2 ? u8path(a.words[1]) : PersonalLibrary::pickFolder();
        if (folder.empty()) return 0;
        if (!folder.root_name().empty() && folder.root_name().native().size() > 2)
            throw Error("Choose a folder on this computer. Network folders are not supported.");
        auto root = fs::canonical(folder);
        if (!fs::is_directory(root) || root == root.root_path()) throw Error("Choose a folder inside the drive, not the whole drive.");
        auto model = loadModel(a);
        const auto bucket = toHex(blake2b(PersonalLibrary::folderName(root)));
#ifdef VS_DESKTOP
        auto location = userStateDirectory() / "libraries" / bucket;
#else
        auto location = fs::current_path() / "personal-vault" / bucket;
#endif
        // The browser page asks for the passphrase. The variable is for tests and scripts.
        std::shared_ptr<Vault> vault;
        if (auto password = envVar("VAULTSEARCH_PASSPHRASE")) {
            vault = PersonalLibrary::open(location,*password,*model,true);
            wipe(*password);
        }
        ServerOptions opt;
        opt.personalRoot = root;
        opt.personalVault = location;
        opt.port = 0;
        std::array<uint8_t,32> nonce{};
        randomBytes(nonce);
        auto code = toHex(nonce);
        opt.launchDigest = toHex(blake2b(code));
        opt.onReady = [code, open = a.has("--open")](int port) {
            auto url = "http://127.0.0.1:"+std::to_string(port)+"/#personal="+code;
            if (open) {
                std::puts("Opening your library in the browser. Use Quit there to stop VaultSearch.");
                std::fflush(stdout);
                openInBrowser(url);
            } else std::cout << url << std::endl;
        };
        servePersonal(vault,model,pool,opt);
        return 0;
    }

    if (cmd == "demo") {
        a.atMost(1);
        fs::path dir = u8path(a.get("--vault", "demo-vault"));
        if (!dir.has_filename() && dir.has_relative_path()) dir = dir.parent_path();  // "folder/"
        auto model = loadModel(a);
        // Someone may start the demo twice; the second one waits and then uses the finished vault.
        if (!fs::is_directory(userStateDirectory())) createPrivateDirectory(userStateDirectory());
        std::optional<FileLock> preparing(std::in_place, userStateDirectory() / "demo.lock");
        if (fs::exists(dir / "vault.json") && !demoIsCurrent(dir, *model, pool)) {
            if (a.has("--vault")) throw Error("this vault was made by a different version; choose another folder");
            std::string time = utcNow();  // it may hold documents that someone imported, so it is kept
            std::erase_if(time, [](char c) { return c == '-' || c == ':'; });
            fs::path old = dir;
            old += ".old-" + time;
            fs::rename(dir, old);
            std::printf("The demo vault was made by an earlier version. It is now called %s, and a new one is made.\n",
                        forTerminal(old.filename().string()).c_str());
        }
        if (!fs::exists(dir / "vault.json")) {
            std::error_code ec;
            if (fs::exists(dir) && !fs::is_empty(dir)) throw Error("directory is not empty: " + dir.string());
            fs::path building = dir;
            building += ".partial";  // so that an interrupted first run is not mistaken for a finished vault
            if (fs::exists(building)) fs::remove_all(building);
            std::printf("Building the demo vault (first run only)\n");
            std::fflush(stdout);
            Vault::create(building, kDemoPassphrase, model->digest(), model->dim());
            Vault v(building, kDemoPassphrase);
            v.updatePolicy(addDemoPolicy);
            auto docs = loadJsonl(resource("data/nist/nist.jsonl"));
            auto internal = loadJsonl(resource("data/internal/internal.jsonl"));
            docs.insert(docs.end(), std::make_move_iterator(internal.begin()), std::make_move_iterator(internal.end()));
            // Without matching precomputed vectors this is only slower: the model runs instead.
            std::optional<VectorCache> cache;
            try {
                cache = VectorCache::load(resource("data/demo.vectors"), *model);
            } catch (const Error&) {
            }
            report(ingest(v, *model, pool, std::move(docs), progressLine(), cache ? &*cache : nullptr));
            fs::remove(dir, ec);
            fs::rename(building, dir);
        }
        preparing.reset();
        Vault v(dir, kDemoPassphrase);
        serveUntilStopped(v, model, pool, a, true);
        return 0;
    }

    const fs::path dir = u8path(a.get("--vault", "vault"));
    if (cmd == "init") {
        a.atMost(1);
        auto model = loadModel(a);
        Vault::create(dir, passphrase(true), model->digest(), model->dim());
        std::cout << "Created an empty vault in " << dir.string() << ".\nThere is no way to recover a lost passphrase.\n";
        return 0;
    }

    static const std::set<std::string> kCommands = {"role",  "user",   "policy", "ingest", "import", "remove", "stats",
                                                    "serve", "search", "show",   "audit",  "eval",   "leaks",   "passphrase", "mcp"};
    if (!kCommands.contains(cmd)) throw Error("unknown command \"" + cmd + "\" (see vaultsearch --help)");
    static const std::map<std::string, size_t> kWords = {{"role", 3}, {"user", 3}, {"policy", 1}, {"stats", 1}, {"serve", 1}, {"mcp", 1},
                                                         {"show", 2}, {"audit", 2}, {"eval", 2}, {"leaks", 2}, {"passphrase", 1}};
    if (const auto most = kWords.find(cmd); most != kWords.end()) a.atMost(most->second);
    if (cmd == "mcp" && !envVar("VAULTSEARCH_PASSPHRASE")) throw Error("set VAULTSEARCH_PASSPHRASE; an assistant cannot type it in");
    Vault vault(dir, passphrase());
    if (!vault.audit().hasWitness())
        std::cerr << "note: this computer has not seen this vault before, so it cannot tell whether it is the latest copy.\n";
    // The change is recorded before it takes effect; if the log cannot be written, nothing changes.
    auto audited = [&](const std::string& action, nlohmann::json detail, const std::function<void(Policy&)>& change) {
        vault.updatePolicy([&](Policy& p) {
            change(p);
            vault.audit().append("operator", action, detail.dump());
        });
        std::cout << "Done.\n";
    };

    if (cmd == "role") {
        if (a.word(1, "action") != "add") throw Error("use: role add NAME");
        const std::string& name = a.word(2, "role name");
        auto inc = list(a.get("--includes"));
        audited("role.add", {{"role", name}, {"includes", inc}}, [&](Policy& p) { p.addRole(name, inc); });
    } else if (cmd == "user") {
        const std::string &act = a.word(1, "action"), &name = a.word(2, "user name");
        if (act == "add") {
            Level level = parseLevel(a.need("--clearance"));
            auto roles = list(a.need("--roles"));
            vault.loadPolicy().checkNewUser(name, roles);  // before someone types a password twice for nothing
            std::string pw = newPassword(name);
            audited("user.add", {{"user", name}, {"clearance", levelName(level)}, {"roles", roles}},
                    [&](Policy& p) { p.addUser(name, a.get("--display", name), pw, level, roles); });
            wipe(pw);
        } else if (act == "set") {
            std::optional<Level> level;
            std::optional<std::vector<std::string>> roles;
            nlohmann::json detail = {{"user", name}};
            if (a.has("--clearance")) detail["clearance"] = levelName(*(level = parseLevel(a.get("--clearance"))));
            if (a.has("--roles")) detail["roles"] = *(roles = list(a.get("--roles")));
            if (!level && !roles) throw Error("nothing to change: give --clearance or --roles");
            audited("user.set", detail, [&](Policy& p) { p.setAccess(name, level, roles); });
        } else if (act == "passwd") {
            if (!vault.loadPolicy().hasUser(name)) throw Error("no such user: " + name);
            std::string pw = newPassword(name);
            audited("user.passwd", {{"user", name}}, [&](Policy& p) { p.setPassword(name, pw); });
            wipe(pw);
        } else if (act == "token") {
            const auto days = static_cast<int64_t>(a.number("--days", 90, 1, 366));
            const std::string label = a.get("--label");
            const int64_t expires = std::time(nullptr) + days * 24 * 60 * 60;
            std::string token;
            vault.updatePolicy([&](Policy& p) {
                token = p.addToken(name, label, expires);
                vault.audit().append("operator", "user.token", nlohmann::json{{"user", name}, {"days", days}, {"label", label}}.dump());
            });
            std::cout << "For programs that search as " << name << " on /mcp of the server, for " << days << " days. It is shown only now:\n\n"
                      << token << "\n\nWhoever has it may read what " << name << " may read. To end it: vaultsearch user revoke " << name << "\n";
            wipe(token);
        } else if (act == "revoke") {
            audited("user.revoke", {{"user", name}}, [&](Policy& p) {
                if (!p.removeTokens(name)) throw Error(name + " has no tokens");
            });
        } else if (act == "disable" || act == "enable") {
            audited("user." + act, {{"user", name}}, [&](Policy& p) { p.setDisabled(name, act == "disable"); });
        } else if (act == "remove") {
            audited("user.remove", {{"user", name}}, [&](Policy& p) { p.removeUser(name); });
        } else {
            throw Error("unknown action: user " + act);
        }
    } else if (cmd == "policy") {
        std::cout << forTerminal(vault.loadPolicy().describe());
    } else if (cmd == "ingest") {
        a.word(1, "file");
        std::vector<Document> docs;
        for (size_t i = 1; i < a.words.size(); ++i)
            if (fs::is_directory(u8path(a.words[i]))) throw Error("ingest reads .jsonl files; for a folder of documents use: vaultsearch import");
        for (size_t i = 1; i < a.words.size(); ++i)
            for (auto& d : loadJsonl(u8path(a.words[i]))) docs.push_back(std::move(d));
        report(ingest(vault, *loadModel(a), pool, std::move(docs), progressLine()));
    } else if (cmd == "import") {
        Acl acl{parseLevel(a.need("--level")), list(a.need("--roles")), list(a.get("--deny"))};
        a.word(1, "file or folder");
        vault.loadPolicy().validate(acl);  // before reading a large folder for nothing
        std::vector<fs::path> paths;
        for (size_t i = 1; i < a.words.size(); ++i) paths.push_back(u8path(a.words[i]));
        FolderImport files = loadFiles(paths, acl);
        for (auto& [name, reason] : files.skipped)
            std::cerr << "skipped " << forTerminal(name) << ": " << forTerminal(reason) << "\n";
        if (files.otherKinds) std::cerr << files.otherKinds << " files of other kinds were left out.\n";
        if (files.docs.empty()) throw Error("nothing to import");
        report(ingest(vault, *loadModel(a), pool, std::move(files.docs), progressLine()));
    } else if (cmd == "remove") {
        a.word(1, "document id");
        std::set<std::string> ids(a.words.begin() + 1, a.words.end());
        vault.updateIndex(pool, [&](const Index& old) {
            for (auto& id : ids)
                if (!old.containsId(id)) throw Error("no such document: " + id);
            auto next = old.with({}, ids, pool);
            vault.audit().append("operator", "index.remove", nlohmann::json{{"ids", ids}}.dump());
            return next;
        });
        std::cout << "Done.\n";
    } else if (cmd == "stats") {
        auto index = vault.loadIndex(pool);
        std::printf("%zu documents, %zu passages, %zu distinct access rules, %zu-dimensional vectors\n", index->docCount(),
                    index->passageCount(), index->shardCount(), index->dim());
    } else if (cmd == "serve") {
        serveUntilStopped(vault, loadModel(a), pool, a, false);
    } else if (cmd == "search") {
        AccessContext who = vault.loadPolicy().actAs(a.need("--as"));
        std::string query;
        a.word(1, "question");
        for (size_t i = 1; i < a.words.size(); ++i) query += (i > 1 ? " " : "") + a.words[i];
        SearchOptions opt;
        opt.mode = parseMode(a.get("--mode", "hybrid"));
        opt.limit = a.number("--limit", 10, 1, SearchOptions::kMaxLimit);
        SearchEngine engine(loadModel(a), vault.loadIndex(pool), pool);
        Glossary::Match match;
        auto hits = engine.search(who, query, opt, &match);
        const bool weak = isWeakMatch(hits, match);
        nlohmann::json ids = nlohmann::json::array();
        for (auto& h : hits) ids.push_back(h.id);
        vault.audit().append("operator", "search",
                             nlohmann::json{{"as", who.user()}, {"query", query}, {"mode", modeName(opt.mode)}, {"results", ids}}.dump());
        if (const std::string also = match.shown(); !weak && !also.empty() && !a.has("--json"))
            std::cout << "Also looked for: " << also << "\n\n";
        printHits(hits, weak, a.has("--json"));
    } else if (cmd == "mcp") {
        answerAssistant(vault, loadModel(a), pool, a.need("--as"));
    } else if (cmd == "show") {
        AccessContext who = vault.loadPolicy().actAs(a.need("--as"));
        const std::string& id = a.word(1, "document id");
        auto index = vault.loadIndex(pool);
        const Document* d = AuthorizedView(*index, who).find(id);
        vault.audit().append("operator", d ? "document.view" : "document.refused", nlohmann::json{{"as", who.user()}, {"id", id}}.dump());
        if (!d) throw Error("no such document");
        std::cout << forTerminal(d->title + "\n" + d->source + " [" + levelName(d->acl.level) + "]\n\n" + d->text) << "\n";
    } else if (cmd == "audit") {
        const std::string& act = a.word(1, "action (verify, show or accept-restore)");
        if (act == "accept-restore") {
            vault.audit().acceptRestore();
            vault.checkHeader();
            std::cout << "Accepted. The audit log records it.\n";
            return 0;
        }
        if (act != "verify" && act != "show") throw Error("use: audit verify, audit show or audit accept-restore");
        vault.checkHeader();
        auto s = vault.audit().verify([&](const std::string& r) {
            if (act == "show") std::cout << plainJson(r) << "\n";
        });
        std::printf("Audit log intact: %llu records, newest tag %s\n", static_cast<unsigned long long>(s.records), s.head.c_str());
    } else if (cmd == "eval") {
        fs::path file = a.words.size() > 1 ? u8path(a.words[1]) : resource("data/eval/queries.json");
        return runEval(vault, loadModel(a), pool, file, a.has("--sweep"));
    } else if (cmd == "leaks") {
        return runLeakCheck(vault, loadModel(a), pool, a.words.size() > 1 ? u8path(a.words[1]) : resource("data/eval/queries.json"));
    } else if (cmd == "passphrase") {
        vault.changePassphrase(newPassphrase());
        std::cout << "Done.\n";
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        disableCoreDumps();
        auto args = utf8Args(argc, argv);
        if (!args.empty()) gProgram = u8path(args[0]);
#ifdef VS_DESKTOP
        if (args.size() < 2) args = {args.empty() ? std::string("VaultSearch") : args[0], "personal", "--open"};
#endif
        return run(Args(args));
    } catch (const std::exception& e) {
#ifdef VS_DESKTOP
        showError(e.what());  // there is no console to print to
#endif
        std::cerr << "error: " << forTerminal(e.what()) << "\n";
        return 1;
    }
}
