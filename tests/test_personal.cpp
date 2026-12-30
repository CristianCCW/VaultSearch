#include "helpers.hpp"
#include "personal.hpp"
#include <condition_variable>
#include <fstream>
#include "httplib.h"

TEST_SUITE_BEGIN("personal");
TEST_CASE("personal source verification reads the original bytes, not the indexed text") {
    TempDir tmp;
    PersonalLibrary library{fs::canonical(tmp.path)};
    auto file = tmp.path/"news.txt";
    const std::string original = "\xef\xbb\xbf" "Blue café four\r\n";
    std::ofstream(file,std::ios::binary) << original;
    Document d;
    d.id = "news.txt";
    d.source = nlohmann::json{{"schema",1},{"relative",d.id},{"digest",toHex(blake2b(original))},{"indexed",utcNow()}}.dump();
    CHECK(library.verify(d).at("state") == "matched");
    CHECK(library.verify(d).at("original") == "Blue café four\r\n");
    std::ofstream(file,std::ios::binary) << "\xef\xbb\xbf" "Blue café five\r\n";
    CHECK(library.verify(d).at("state") == "changed");
    fs::rename(file,tmp.path/"moved.txt");
    CHECK(library.verify(d).at("state") == "missing");
    d.id = "../other.txt";
    d.source = nlohmann::json{{"schema",1},{"relative",d.id},{"digest","x"}}.dump();
    CHECK(library.verify(d).at("state") == "invalid path");
    d.source = "file import";
    CHECK_THROWS_AS(PersonalLibrary::record(d),Error);
}
TEST_CASE("personal import keeps failed updates out of the stored index") {
    TempDir tmp;
    ThreadPool pool(2);
    auto dir = tmp.path/"fiction";
    fs::create_directory(dir);
    auto m = model();
    Vault::create(tmp.path/"vault", kPass, m->digest(),m->dim(),kFastKdf);
    Vault v(tmp.path/"vault", kPass);
    PersonalLibrary library{fs::canonical(dir)};
    auto manage = [&](std::string action, std::string id="") {return library.manage(v,*m,pool,action,id);};
    std::ofstream(dir/"a.txt") << "Copper lighthouse.";
    std::ofstream(dir/"empty.txt");
    std::ofstream(dir/"other.pdf") << "fictional unsupported file";
    auto result = manage("import");
    CHECK(result["items"].size() == 1);
    CHECK(result["report"].size() == 3);
    CHECK(manage("reindex","a.txt")["report"][0]["status"] == "unchanged");
    std::ofstream(dir/"a.txt",std::ios::binary).put(static_cast<char>(0xff));
    CHECK(manage("reindex","a.txt")["report"][0]["status"] == "failed");
    CHECK(manage("verify","a.txt")["state"] == "changed");
    CHECK(v.loadIndex(pool)->extract("a.txt")->doc.text == "Copper lighthouse.");
    CHECK_THROWS_AS(manage("verify","../a.txt"), Error);
    CHECK(manage("remove","a.txt")["items"].empty());
    CHECK(fs::exists(dir/"a.txt"));
}
TEST_CASE("personal nested files require a supported type and a single regular name") {
    TempDir tmp;
    auto root = fs::canonical(tmp.path);
    PersonalLibrary library{root};
    fs::create_directory(root/"North");
    auto source = root/"North"/"Notes.MARKDOWN";
    std::ofstream(source) << "Orchid schedule";
    auto state = [&](const std::string& key) {
        Document d;
        d.id = key;
        d.source = nlohmann::json{{"schema",1},{"relative",key},{"digest",toHex(blake2b("Orchid schedule"))}}.dump();
        return library.verify(d).at("state").get<std::string>();
    };
    CHECK(state("North/Notes.MARKDOWN") == "matched");
    CHECK(state("North/../North/Notes.MARKDOWN") == "invalid path");
    CHECK(state("North/Notes.MARKDOWN:stream") == "invalid path");
    std::ofstream(root/"North"/"Other.bin") << "Orchid schedule";
    CHECK(state("North/Other.bin") == "unsupported");
    std::error_code ec;
    fs::create_hard_link(source,root/"Second.txt",ec);
    if (!ec) CHECK(state("North/Notes.MARKDOWN") == "choose a regular file without links");
}

namespace {
// A personal server with a locked library, driven only over HTTP.
struct Local {
    TempDir tmp;
    fs::path root, vault = tmp.path / "vault";
    ThreadPool pool{2};
    std::thread thread;
    std::function<void()> stop;
    std::atomic<bool> ended{false};
    int port = 0;
    std::string code = "launch-code", cookie;

    explicit Local(ServerOptions opt = {}, bool ready = false) {
        fs::create_directory(tmp.path / "docs");
        root = fs::canonical(tmp.path / "docs");
        if (ready) Vault::create(vault, kPass, model()->digest(), model()->dim(), kFastKdf);
        std::mutex m;
        std::condition_variable cv;
        opt.port = 0;
        opt.personalRoot = root;
        opt.personalVault = vault;
        opt.launchDigest = toHex(blake2b(code));
        opt.onStopper = [&](auto s) { stop = s; };
        opt.onReady = [&](int p) {
            std::lock_guard lk(m);
            port = p;
            cv.notify_all();
        };
        thread = std::thread([this, opt] { servePersonal(nullptr, model(), pool, opt); ended = true; });
        std::unique_lock lk(m);
        cv.wait(lk, [&] { return port != 0; });
        for (int i = 0; i < 100 && !httplib::Client("127.0.0.1", port).Get("/"); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ~Local() {
        stop();
        thread.join();
    }
    int post(const std::string& path, const nlohmann::json& body, nlohmann::json* out = nullptr, httplib::Headers headers = {}) {
        httplib::Client c("127.0.0.1", port);
        c.set_read_timeout(60);
        headers.emplace("Cookie", cookie);
        auto r = c.Post(path, headers, body.dump(), "application/json");
        if (!r) return 0;
        if (r->has_header("Set-Cookie")) cookie = r->get_header_value("Set-Cookie").substr(0, r->get_header_value("Set-Cookie").find(';'));
        if (out) *out = nlohmann::json::parse(r->body);
        return r->status;
    }
    nlohmann::json me() {
        httplib::Client c("127.0.0.1", port);
        return nlohmann::json::parse(c.Get("/api/me", httplib::Headers{{"Cookie", cookie}})->body);
    }
    int start() { return post("/api/personal/start", {{"code", code}}); }
    int unlock(const std::string& p) { return post("/api/personal/unlock", {{"passphrase", p}}); }
};
void put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}
}  // namespace

TEST_CASE("a new library is set up only from the launched page, then locks and unlocks") {
    Local s;
    CHECK(s.me()["state"] == "new");
    CHECK_FALSE(s.me().contains("folder"));
    CHECK(s.unlock(kPass) == 401);  // some other local program must not choose the passphrase
    CHECK_FALSE(fs::exists(s.vault));
    CHECK(s.post("/api/personal/start", {{"code", "wrong"}}) == 401);
    CHECK(s.start() == 200);
    CHECK(s.start() == 401);  // the code works once
    CHECK(s.me()["folder"] == "docs");
    CHECK(s.post("/api/library", {{"action", "list"}}) == 423);
    CHECK(s.post("/api/search", {{"query", "x"}}) == 423);
    CHECK(s.unlock("too short") == 400);
    put(s.vault / "policy.vault", "left by an interrupted setup");
    CHECK(s.unlock(kPass) == 200);
    CHECK(s.me()["state"] == "open");
    put(s.root / "a.txt", "Copper lighthouse opens in May.");
    CHECK(s.post("/api/library", {{"action", "import"}}) == 200);
    const std::string old = s.cookie;
    CHECK(s.post("/api/personal/lock", nlohmann::json::object()) == 200);
    CHECK(s.me()["state"] == "locked");
    s.cookie = old;  // a copied cookie does not survive the lock
    CHECK(s.post("/api/search", {{"query", "lighthouse"}}) == 401);
    CHECK(s.unlock("wrong passphrase, long enough") == 401);
    CHECK(s.unlock(kPass) == 200);
    nlohmann::json found;
    CHECK(s.post("/api/search", {{"query", "lighthouse"}}, &found) == 200);
    CHECK(found["results"][0]["id"] == "a.txt");
    CHECK(found["results"][0]["modified"].get<std::string>().size() == 20);
}
TEST_CASE("a damaged library, or one put back to an older state, stays closed and says so") {
    Local s;
    REQUIRE(s.start() == 200);
    REQUIRE(s.unlock(kPass) == 200);
    const auto lock = [&] { return s.post("/api/personal/lock", nlohmann::json::object()); };
    const auto import = [&] { return s.post("/api/library", {{"action", "import"}}); };
    put(s.root / "a.txt", "Copper lighthouse opens in May.");
    REQUIRE(import() == 200);
    const Bytes older = readFile(s.vault / "index.vault");
    put(s.root / "b.txt", "The silver bridge closes in June.");
    REQUIRE(import() == 200);
    REQUIRE(lock() == 200);
    const auto refused = [&](const char* name, Bytes changed) {
        const Bytes good = readFile(s.vault / name);
        put(s.vault / name, std::string(changed.begin(), changed.end()));
        nlohmann::json said;
        CHECK(s.post("/api/personal/unlock", {{"passphrase", kPass}}, &said) == 409);
        CHECK(said["error"].get<std::string>().starts_with("This library cannot be opened."));
        CHECK(s.me()["state"] == "locked");
        CHECK(s.post("/api/search", {{"query", "lighthouse"}}) != 200);
        put(s.vault / name, std::string(good.begin(), good.end()));
    };
    for (const char* name : {"policy.vault", "index.vault"}) {
        Bytes b = readFile(s.vault / name);
        b[b.size() / 2] ^= 1;
        refused(name, b);
        refused(name, {});
    }
    refused("index.vault", older);
    CHECK(s.unlock(kPass) == 200);  // damage is not a wrong passphrase, so nobody has to wait
    nlohmann::json found;
    CHECK(s.post("/api/search", {{"query", "silver bridge"}}, &found) == 200);
    CHECK(found["results"][0]["id"] == "b.txt");
}
TEST_CASE("guessing a personal passphrase is slowed down") {
    Local s({}, true);
    int refused = 0;
    for (int i = 1; i <= 8 && !refused; ++i)
        if (s.unlock("guess number " + std::to_string(i) + " of many") == 429) refused = i;
    CHECK(refused >= 5);
    CHECK(refused <= 6);
    CHECK(s.unlock(kPass) == 429);
}
TEST_CASE("an unattended personal library locks itself, and later the process ends") {
    ServerOptions opt;
    opt.idleLimit = std::chrono::seconds(1);
    opt.quitAfter = std::chrono::seconds(7);
    Local s(opt, true);
    REQUIRE(s.unlock(kPass) == 200);
    CHECK(s.me()["state"] == "open");
    std::this_thread::sleep_for(std::chrono::milliseconds(3300));
    CHECK(s.me()["state"] == "locked");
    for (int i = 0; i < 120 && !s.ended; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(s.ended);
}
TEST_CASE("a library that was just unlocked is not taken for an unattended one") {
    ServerOptions opt;
    opt.watchEvery = std::chrono::milliseconds(1);  // looks nearly all the time, so a gap would show
    Local s(opt, true);
    int open = 0;
    for (int i = 0; i < 40; ++i) {
        REQUIRE(s.unlock(kPass) == 200);
        open += s.me()["state"] == "open";
        s.post("/api/personal/lock", nlohmann::json::object());
    }
    CHECK(open == 40);
}
TEST_CASE("quit ends the process, but not for a stranger") {
    Local s({}, true);
    REQUIRE(s.unlock(kPass) == 200);
    const std::string mine = s.cookie;
    s.cookie.clear();
    CHECK(s.post("/api/personal/quit", nlohmann::json::object()) == 401);
    s.cookie = mine;
    CHECK(s.post("/api/personal/quit", nlohmann::json::object()) == 200);
    for (int i = 0; i < 50 && !s.ended; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(s.ended);
}
TEST_CASE("a personal server answers only its own page on this computer") {
    Local s({}, true);
    REQUIRE(s.unlock(kPass) == 200);
    const nlohmann::json q = {{"query", "x"}};
    CHECK(s.post("/api/search", q) == 200);
    CHECK(s.post("/api/search", q, nullptr, {{"Host", "evil.example"}}) == 421);
    CHECK(s.post("/api/search", q, nullptr, {{"Origin", "http://evil.example"}}) == 403);
    CHECK(s.post("/api/search", q, nullptr, {{"Origin", "http://127.0.0.1:1"}}) == 403);
    CHECK(s.post("/api/personal/quit", q, nullptr, {{"Origin", "null"}}) == 403);
    CHECK(s.post("/api/personal/unlock", {{"passphrase", kPass}}, nullptr, {{"Origin", "http://evil.example"}}) == 403);
    // Bound to loopback: the computer's other addresses do not answer.
    char host[256]{};
    REQUIRE(gethostname(host, sizeof host) == 0);
    addrinfo hint{}, *list = nullptr;
    hint.ai_family = AF_INET;
    if (getaddrinfo(host, nullptr, &hint, &list) == 0) {
        for (auto* a = list; a; a = a->ai_next) {
            char ip[64]{};
            getnameinfo(a->ai_addr, static_cast<socklen_t>(a->ai_addrlen), ip, sizeof ip, nullptr, 0, NI_NUMERICHOST);
            if (std::string(ip).starts_with("127.")) continue;
            httplib::Client c(ip, s.port);
            c.set_connection_timeout(1);
            CHECK_FALSE(c.Get("/"));
        }
        freeaddrinfo(list);
    }
}
TEST_CASE("nothing outside the chosen folder can be read or opened") {
    Local s({}, true);
    REQUIRE(s.unlock(kPass) == 200);
    put(s.tmp.path / "secret.txt", "Outside the library.");
    put(s.tmp.path / "elsewhere" / "deep.txt", "Behind a junction.");
    put(s.root / "in.txt", "Inside the library.");
#ifdef _WIN32
    const std::string link = "cmd /c mklink /J \"" + (s.root / "jump").string() + "\" \"" + (s.tmp.path / "elsewhere").string() + "\" >nul";
    REQUIRE(std::system(link.c_str()) == 0);
#endif
    std::error_code ec;
    fs::create_hard_link(s.tmp.path / "secret.txt", s.root / "hard.txt", ec);
    nlohmann::json report;
    REQUIRE(s.post("/api/library", {{"action", "import"}}, &report) == 200);
    CHECK(report["items"].size() == 1);
    CHECK(report.dump().find("deep.txt") == std::string::npos);
    CHECK(report.dump().find("Outside") == std::string::npos);
    for (const char* id : {"../secret.txt", "..\\secret.txt", "jump/deep.txt", "hard.txt", "C:/Windows/win.ini", "//server/share/a.txt", "in.txt::$DATA", "in.txt.", "CON"})
        for (const char* action : {"verify", "open", "reveal", "reindex", "remove"}) {
            CAPTURE(id);
            CHECK(s.post("/api/library", {{"action", action}, {"id", id}}) == 409);
            CHECK(s.post("/api/document", {{"id", id}}) == 404);
        }
}
TEST_CASE("file names and text come back as JSON data under a policy that runs no injected script") {
    Local s({}, true);
    REQUIRE(s.unlock(kPass) == 200);
    const std::string name = "x' onmouseover='alert(1) &lt;b&gt;.txt", text = "<script>alert(1)</script> \"Copper\" </pre><img src=x onerror=alert(2)>";
    put(s.root / name, text);
    REQUIRE(s.post("/api/library", {{"action", "import"}}) == 200);
    nlohmann::json doc;
    CHECK(s.post("/api/document", {{"id", name}}, &doc) == 200);
    CHECK(doc["text"] == text);
    httplib::Client c("127.0.0.1", s.port);
    auto r = c.Post("/api/document", httplib::Headers{{"Cookie", s.cookie}}, nlohmann::json{{"id", name}}.dump(), "application/json");
    CHECK(r->get_header_value("Content-Type") == "application/json");
    CHECK(r->get_header_value("X-Content-Type-Options") == "nosniff");
    const auto csp = c.Get("/")->get_header_value("Content-Security-Policy");
    CHECK(csp.find("script-src 'self'") != std::string::npos);
    CHECK(csp.find("unsafe") == std::string::npos);
}
TEST_CASE("a result in a PDF names its page, and a library from before page numbers gets them with a refresh") {
    Local s({}, true);
    REQUIRE(s.unlock(kPass) == 200);
    std::string filler;
    for (int i = 0; i < 60; ++i) filler += "Visitors sign the register at gate " + std::to_string(i) + ". ";
    put(s.root / "Handbook.pdf", pdfOf({filler, "", "The violet cabinet holds spare badges.", filler}));
    put(s.root / "Notes.txt", "Lunch vouchers are in the drawer.");
    nlohmann::json done, found, doc;
    REQUIRE(s.post("/api/library", {{"action", "import"}}, &done) == 200);
    const auto page = [&](const char* q) {
        REQUIRE(s.post("/api/search", {{"query", q}}, &found) == 200);
        REQUIRE(!found["results"].empty());
        return found["results"][0].value("pages", nlohmann::json());
    };
    CHECK(page("violet cabinet") == nlohmann::json{3, 3});
    CHECK(page("lunch vouchers").is_null());
    REQUIRE(s.post("/api/document", {{"id", "Handbook.pdf"}}, &doc) == 200);
    CHECK(std::ranges::count(doc["text"].get<std::string>(), '\f') == 4);
    CHECK(s.post("/api/library", {{"action", "verify"}, {"id", "Handbook.pdf"}}, &doc) == 200);
    CHECK(doc["state"] == "matched");

    // As an earlier version stored it: the same file, but nothing about pages.
    {
        Vault other(s.vault, kPass);
        ThreadPool pool(1);
        other.updateIndex(pool, [&](const Index& now) {
            Document d = now.extract("Handbook.pdf")->doc;
            std::erase(d.text, '\f');
            auto record = nlohmann::json::parse(d.source);
            record.erase("reader");
            d.source = record.dump();
            std::vector<EmbeddedDocument> put;
            put.push_back(embedDocument(d, *model()));
            return now.with(std::move(put), {}, pool);
        });
    }
    CHECK(page("violet cabinet").is_null());
    REQUIRE(s.post("/api/library", {{"action", "preview"}}, &done) == 200);
    for (auto& row : done["report"]) CHECK(row["change"] == (row["id"] == "Handbook.pdf" ? "read again" : "unchanged"));
    REQUIRE(s.post("/api/library", {{"action", "apply"}, {"id", done["preview"]}}, &done) == 200);
    CHECK(page("violet cabinet") == nlohmann::json{3, 3});
    REQUIRE(s.post("/api/library", {{"action", "preview"}}, &done) == 200);
    for (auto& row : done["report"]) CHECK(row["change"] == "unchanged");
}
TEST_CASE("the words that answer a question are named and marked, and a passage without an answer is not called strong") {
    Local s({}, true);
    REQUIRE(s.unlock(kPass) == 200);
    std::string filler;
    for (int i = 0; i < 25; ++i) filler += "Visitors sign the register at gate " + std::to_string(i) + ". ";
    const std::string sentence = "The boiler is serviced by Hartwell Heating every October.";
    put(s.root / "Building.txt", filler + sentence + " " + filler);
    put(s.root / "Boiler_room.txt", "The boiler room is locked. The boiler is loud. Ask before you enter the boiler room.");
    put(s.root / "Plan.pdf", pdfOf({filler, "The violet cabinet was bought in March 2021."}));
    nlohmann::json done, found, doc;
    REQUIRE(s.post("/api/library", {{"action", "import"}}, &done) == 200);
    const auto ask = [&](const char* q) {
        REQUIRE(s.post("/api/search", {{"query", q}}, &found) == 200);
        REQUIRE(!found["results"].empty());
        std::string marked;
        for (auto& part : found["results"][0]["snippet"])
            if (part.value("answer", false)) marked += part["text"];
        CHECK(marked == (found.contains("answer") ? found["answer"].get<std::string>() : std::string()));
        return found["state"].get<std::string>();
    };
    CHECK(ask("Which company services the boiler?") == "strong");
    CHECK(found["results"][0]["id"] == "Building.txt");
    CHECK(found["answer"] == "Hartwell Heating");
    REQUIRE(s.post("/api/document", {{"id", "Building.txt"}}, &doc) == 200);
    const auto range = found["results"][0]["answer"].get<std::vector<size_t>>();
    CHECK(doc["text"].get<std::string>().substr(range[0], range[1] - range[0]) == "Hartwell Heating");
    CHECK(ask("When was the violet cabinet bought?") == "strong");
    CHECK(found["answer"] == "March 2021");
    CHECK(found["results"][0]["pages"] == nlohmann::json{2, 2});
    CHECK(ask("Who painted the violet cabinet?") == "related");
    CHECK(!found["reason"].get<std::string>().empty());
    // Two versions of one file with different answers: both are given.
    const std::string rest = " The key is kept at the desk. The ladder is returned to the store room after use and signed off by the warden.";
    put(s.root / "Ladder v1.txt", "The ladder may be borrowed for 14 days." + rest);
    put(s.root / "Ladder v2.txt", "The ladder may be borrowed for 7 days." + rest);
    REQUIRE(s.post("/api/library", {{"action", "import"}}, &done) == 200);
    CHECK(ask("How many days may the ladder be borrowed?") == "strong");
    REQUIRE(found.contains("others"));
    REQUIRE(found["others"].size() == 1);
    CHECK(found["others"][0]["id"] != found["results"][0]["id"]);
    CHECK(found["others"][0]["answer"] != found["answer"]);
    put(s.root / "Ladder v2.txt", "The ladder may be borrowed for up to 14 days!" + rest);
    REQUIRE(s.post("/api/library", {{"action", "reindex"}, {"id", "Ladder v2.txt"}}, &done) == 200);
    CHECK(ask("How many days may the ladder be borrowed?") == "strong");
    CHECK_FALSE(found.contains("others"));
    // A value comes from the row that the question names, not from the rows around it.
    put(s.root / "Suppliers.csv", "Supplier,Service,Notice period,Owner\nHalden Office,Furniture,5 months,Mira Lund\nClearwater,Window cleaning,6 months,Joel Park\n"
                                  "Redfern,Night guards,2 months,Ana Silva\nTellmark,Phone lines,4 months,Mira Lund\nPolar Data,Backup,3 months,Ivo Brandt\n");
    REQUIRE(s.post("/api/library", {{"action", "import"}}, &done) == 200);
    for (auto& [supplier, months] : {std::pair{"Clearwater", "6 months"}, {"Tellmark", "4 months"}, {"Polar Data", "3 months"}}) {
        CHECK(ask(("What is the notice period for " + std::string(supplier) + "?").c_str()) == "strong");
        CHECK(found["results"][0]["id"] == "Suppliers.csv");
        CHECK(found["answer"] == months);
    }
    // A few keywords are no question. They are judged as before.
    CHECK(ask("violet cabinet") == "strong");
    CHECK(!found["results"][0].contains("margin"));
}
TEST_CASE("other versions of a result are shown with dates, unrelated files are not") {
    Local s({}, true);
    REQUIRE(s.unlock(kPass) == 200);
    const std::string rest = " Visitors sign the register at the east gate. Badges are returned on leaving. Escorts stay with their guests at all times.";
    put(s.root / "Visitors v1.txt", "Parking costs ten euros." + rest);
    put(s.root / "Visitors v2 FINAL.txt", "Parking costs twelve euros." + rest);
    put(s.root / "Copy" / "Visitors v1.txt", "Parking costs ten euros." + rest);
    put(s.root / "Lunch.txt", "Visitors parking near the canteen should buy lunch vouchers from the machine beside the stairs every morning.");
    REQUIRE(s.post("/api/library", {{"action", "import"}}) == 200);
    nlohmann::json found;
    REQUIRE(s.post("/api/search", {{"query", "visitors parking"}, {"limit", 4}}, &found) == 200);
    REQUIRE(found["results"].size() >= 3);
    for (auto& hit : found["results"]) {
        CAPTURE(hit["id"].get<std::string>());
        CHECK(hit["versions"].size() == (hit["id"] == "Lunch.txt" ? 0 : 2));
        for (auto& v : hit["versions"]) CHECK(v["identical"] == (hit["id"].get<std::string>().ends_with("v1.txt") && v["id"].get<std::string>().ends_with("v1.txt")));
    }
    CHECK(PersonalLibrary::versionNames("a/Plan v2.docx", "b/plan (copy).txt"));
    CHECK_FALSE(PersonalLibrary::versionNames("Plan.docx", "Plane.docx"));
    CHECK_FALSE(PersonalLibrary::versionNames("2027.txt", "2028.txt"));
}
TEST_SUITE_END();
