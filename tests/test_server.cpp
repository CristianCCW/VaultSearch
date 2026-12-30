// Black-box tests over real HTTP.
#include <condition_variable>

#include "helpers.hpp"
#include "httplib.h"

using nlohmann::json;

TEST_SUITE_BEGIN("server");

namespace {
struct Running {
    TempDir tmp;
    fs::path dir = tmp.path / "v";
    ThreadPool pool{2};
    std::unique_ptr<Vault> vault;
    std::thread thread;
    std::function<void()> stop;
    int port = 0;

    explicit Running(ServerOptions opt = {}) {
        Vault::create(dir, kPass, model()->digest(), model()->dim(), kFastKdf);
        vault = std::make_unique<Vault>(dir, kPass);
        vault->updatePolicy(addDemoPolicy);
        vault->updateIndex(pool, [&](const Index& o) { return Index::build(corpus(), o.dim(), o.modelDigest(), pool); });
        std::mutex m;
        std::condition_variable cv;
        opt.port = 0;
        opt.onStopper = [&](auto s) { stop = s; };
        opt.onReady = [&](int p) {
            std::lock_guard lk(m);
            port = p;
            cv.notify_all();
        };
        thread = std::thread([this, opt] { serve(*vault, model(), pool, opt); });
        std::unique_lock lk(m);
        cv.wait(lk, [&] { return port != 0; });
        for (int i = 0; i < 100 && !httplib::Client("127.0.0.1", port).Get("/"); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ~Running() {
        stop();
        thread.join();
    }
};

struct Browser {
    int port;
    httplib::Headers headers;
    explicit Browser(const Running& r) : port(r.port) {}

    httplib::Result post(const std::string& path, const json& body, const char* type = "application/json") {
        httplib::Client c("127.0.0.1", port);
        c.set_read_timeout(60);
        return c.Post(path, headers, body.dump(), type);
    }
    httplib::Result get(const std::string& path) {
        httplib::Client c("127.0.0.1", port);
        c.set_read_timeout(60);
        return c.Get(path, headers);
    }
    httplib::Result login(const std::string& user, const std::string& pw = kDemoPassword) {
        auto r = post("/api/login", {{"user", user}, {"password", pw}});
        if (r && r->status == 200) {
            std::string c = r->get_header_value("Set-Cookie");
            headers.erase("Cookie");
            headers.emplace("Cookie", c.substr(0, c.find(';')));
        }
        return r;
    }
};
}  // namespace

TEST_CASE("nothing is available without signing in") {
    Running s;
    Browser b(s);
    CHECK(json::parse(b.get("/api/me")->body)["user"] == nullptr);
    CHECK(b.post("/api/search", {{"query", "password"}})->status == 401);
    CHECK(b.post("/api/document", {{"id", "MD-POL-001"}})->status == 401);
    CHECK(b.get("/api/audit")->status == 401);
    b.headers.emplace("Cookie", "vs_session_" + std::to_string(s.port) + "=" + std::string(64, 'a'));
    CHECK(b.post("/api/search", {{"query", "password"}})->status == 401);
    CHECK(json::parse(b.get("/api/demo")->body)["password"] == "");  // demo mode is off
    CHECK(b.get("/")->status == 200);
    CHECK(b.get("/../vault.json")->status == 404);
}

TEST_CASE("sign-in: cookie flags, uniform failures, throttling") {
    Running s;
    Browser b(s);
    auto ok = b.login("maya.chen");
    REQUIRE(ok->status == 200);
    std::string cookie = ok->get_header_value("Set-Cookie");
    CHECK(cookie.find("HttpOnly") != std::string::npos);
    CHECK(cookie.find("SameSite=Strict") != std::string::npos);

    Browser c(s);
    auto wrong = c.login("maya.chen", "wrong password here"), unknown = c.login("no.such.user", "wrong password here");
    CHECK((wrong->status == 401 && unknown->status == 401));
    CHECK(wrong->body == unknown->body);
    for (const char* name : {"priya.nair", "no.such.user"}) {
        int refusedAt = 0;
        for (int i = 1; i <= 8 && !refusedAt; ++i)
            if (c.login(name, "guess number " + std::to_string(i))->status == 429) refusedAt = i;
        CHECK(refusedAt >= 5);
        CHECK(refusedAt <= 6);
    }
    CHECK(c.login("priya.nair")->status == 429);     // even the right password waits
    CHECK(c.login("victoria.reyes")->status == 200);  // others are unaffected
}

TEST_CASE("answers contain only what the user may read") {
    Running s;
    Policy policy = demoPolicy();
    for (auto& u : demoUsers()) {
        Browser b(s);
        REQUIRE(b.login(u.name)->status == 200);
        AccessContext who = policy.actAs(u.name);
        for (const char* q : {"Nightjar acquisition Brightwater", "salary bands", "critical vulnerabilities VULN-318"}) {
            auto r = b.post("/api/search", {{"query", q}});
            REQUIRE(r->status == 200);
            for (auto& d : corpus())
                if (!who.canRead(d.doc.acl)) {
                    CHECK(r->body.find("\"" + d.doc.id + "\"") == std::string::npos);
                    CHECK(r->body.find(d.doc.title) == std::string::npos);
                }
        }
        for (auto& d : corpus()) {
            if (d.doc.id.starts_with("NIST")) continue;
            auto r = b.post("/api/document", {{"id", d.doc.id}});
            CHECK(r->status == (who.canRead(d.doc.acl) ? 200 : 404));
        }
    }
    Browser b(s);
    b.login("sam.okafor");
    auto forbidden = b.post("/api/document", {{"id", "MD-LEG-070"}}), missing = b.post("/api/document", {{"id", "MD-XYZ-999"}});
    CHECK(forbidden->body == missing->body);
    CHECK(forbidden->headers.size() == missing->headers.size());
}

TEST_CASE("the server inside a web page answers like the one on a port") {
    Running s;
    ServerOptions opt;
    opt.port = 8080;
    LocalServer local(*s.vault, model(), s.pool, opt);
    std::string cookie;
    size_t found = 0;
    const auto ask = [&](const std::string& path, const json& body, const char* host = "127.0.0.1:8080") {
        const std::string data = body.is_null() ? "" : body.dump();
        return local.answer((body.is_null() ? "GET " : "POST ") + path + " HTTP/1.1\r\nHost: " + host + "\r\nCookie: " + cookie +
                            "\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(data.size()) + "\r\n\r\n" + data);
    };
    const auto bodyOf = [](const std::string& answer) { return json::parse(answer.substr(answer.find("\r\n\r\n") + 4)); };
    CHECK(ask("/", nullptr).starts_with("HTTP/1.1 200"));
    CHECK(ask("/", nullptr, "evil.example").starts_with("HTTP/1.1 4"));
    CHECK(ask("/api/search", {{"query", "password"}}).starts_with("HTTP/1.1 401"));
    for (const char* name : {"maya.chen", "victoria.reyes"}) {
        const std::string in = ask("/api/login", {{"user", name}, {"password", kDemoPassword}});
        const size_t at = in.find("Set-Cookie: ");
        REQUIRE(at != std::string::npos);
        cookie = in.substr(at + 12, in.find(';', at) - at - 12);
        Browser b(s);
        REQUIRE(b.login(name)->status == 200);
        for (const char* q : {"password", "salary bands", "merger"}) {
            const json here = bodyOf(ask("/api/search", {{"query", q}})), there = json::parse(b.post("/api/search", {{"query", q}})->body);
            CHECK(here["results"] == there["results"]);
            found += here["results"].size();
        }
    }
    CHECK(found > 0);
}

TEST_CASE("the demo compares two people without showing either more than they may read") {
    const auto ask = [](Browser& b, const json& q, const char* left = "sam.okafor", const char* right = "victoria.reyes") {
        return b.post("/api/demo/compare", {{"query", q}, {"left", left}, {"right", right}});
    };
    Running plain;
    Browser stranger(plain);
    CHECK(ask(stranger, "salary")->status == 404);  // only in the demo

    ServerOptions opt;
    opt.demo = true;
    Running s(opt);
    Browser b(s);
    const Policy policy = demoPolicy();
    size_t influenced = 0;
    for (const char* q : {"What do engineers earn here?", "Brightwater", "someone pretended to be a vendor to steal money", "salary bands"}) {
        auto r = ask(b, q);
        REQUIRE(r->status == 200);
        const json j = json::parse(r->body);
        CHECK(j["documents"] == corpus().size());
        REQUIRE(j["people"].size() == 2);
        for (auto& p : j["people"]) {
            const std::string name = p["user"];
            const AccessContext who = policy.actAs(name);
            size_t readable = 0;
            for (auto& d : corpus()) {
                readable += who.canRead(d.doc.acl);
                if (who.canRead(d.doc.acl)) continue;
                CHECK(p.dump().find(d.doc.id + "\"") == std::string::npos);
                CHECK(p.dump().find(d.doc.title) == std::string::npos);
            }
            CHECK(p["readable"] == readable);
            Browser signedIn(s);
            REQUIRE(signedIn.login(name)->status == 200);
            const json own = json::parse(signedIn.post("/api/search", {{"query", q}})->body);
            CHECK(p["weak"] == own["weak"]);
            REQUIRE(p["results"].size() == own["results"].size());
            for (size_t i = 0; i < own["results"].size(); ++i)
                for (const char* key : {"id", "score"}) CHECK(p["results"][i][key] == own["results"][i][key]);
            influenced += name == "sam.okafor" && p["filtered"] != p["results"];
        }
    }
    CHECK(influenced > 0);  // the usual design does let hidden documents through, or there would be nothing to show

    CHECK(ask(b, 5)->status == 400);
    CHECK(ask(b, std::string(3000, 'a'))->status == 400);
    CHECK(ask(b, "salary", "sam.okafor", "nobody.here")->status == 400);
    Vault other(s.dir, kPass);
    other.updatePolicy([](Policy& p) { p.setPassword("victoria.reyes", "no longer the public one"); });
    CHECK(ask(b, "salary")->status == 400);
    CHECK(ask(b, "salary", "sam.okafor", "maya.chen")->status == 200);
    Browser alex(s);
    alex.login("alex.kim");
    const json log = json::parse(alex.get("/api/audit")->body)["records"];
    CHECK(std::any_of(log.begin(), log.end(), [](auto& r) { return r["action"] == "compare" && r["actor"] == "victoria.reyes" && r["detail"]["query"] == "Brightwater"; }));
}

TEST_CASE("the number of results can be chosen, and each names its passage") {
    Running s;
    Browser b(s);
    b.login("maya.chen");
    const auto ask = [&](const json& limit) { return b.post("/api/search", {{"query", "protect passwords"}, {"limit", limit}}); };
    const json few = json::parse(ask(3)->body)["results"], many = json::parse(ask(30)->body)["results"];
    CHECK(few.size() == 3);
    REQUIRE(many.size() == 30);
    for (size_t i = 0; i < 3; ++i) CHECK(few[i] == many[i]);
    const std::string text = json::parse(b.post("/api/document", {{"id", few[0]["id"]}})->body)["text"];
    CHECK(few[0]["passage"][0].get<size_t>() < few[0]["passage"][1].get<size_t>());
    const Passage shown{few[0]["passage"][0], few[0]["passage"][1]};
    const auto all = splitPassages(text, model()->tokenizer(), 160);
    CHECK(std::any_of(all.begin(), all.end(), [&](auto& p) { return p.begin == shown.begin && p.end == shown.end; }));
    for (const json& bad : {json(0), json(51), json(-1), json("5"), json(1.5), json(nullptr)}) CHECK(ask(bad)->status == 400);
}

TEST_CASE("revoked rights and passwords take effect at once") {
    Running s;
    Browser b(s);
    b.login("maya.chen");
    CHECK(b.post("/api/document", {{"id", "MD-SEC-044"}})->status == 200);
    Vault other(s.dir, kPass);  // like the command line in another process
    other.updatePolicy([](Policy& p) { p.setAccess("maya.chen", Level::Internal, {}); });
    CHECK(b.post("/api/document", {{"id", "MD-SEC-044"}})->status == 404);
    CHECK(b.post("/api/document", {{"id", "MD-POL-001"}})->status == 200);
    other.updatePolicy([](Policy& p) { p.setDisabled("maya.chen", true); });
    CHECK(b.post("/api/document", {{"id", "MD-POL-001"}})->status == 401);

    Browser c(s);
    c.login("lena.fischer");
    CHECK(c.post("/api/document", {{"id", "MD-ENG-020"}})->status == 200);
    ThreadPool pool(1);
    other.updateIndex(pool, [&](const Index& o) {
        auto docs = o.exportAll();
        std::erase_if(docs, [](auto& d) { return d.doc.id == "MD-ENG-020"; });
        return Index::build(std::move(docs), o.dim(), o.modelDigest(), pool);
    });
    CHECK(c.post("/api/document", {{"id", "MD-ENG-020"}})->status == 404);
    std::string old = c.headers.find("Cookie")->second;
    CHECK(c.post("/api/logout", json::object())->status == 200);
    c.headers.emplace("Cookie", old);
    CHECK(json::parse(c.get("/api/me")->body)["user"] == nullptr);
}

TEST_CASE("reading a changed vault ahead never shows an old state, and survives damage") {
    ServerOptions opt;
    opt.watchEvery = std::chrono::milliseconds(1);  // reads ahead nearly all the time
    Running s(opt);
    Browser b(s);
    REQUIRE(b.login("lena.fischer")->status == 200);
    const auto status = [&] { return b.post("/api/document", {{"id", "MD-ENG-020"}})->status; };
    Vault other(s.dir, kPass);  // like the command line in another process
    ThreadPool pool(1);
    const auto store = [&](bool with) {
        other.updateIndex(pool, [&](const Index& o) {
            auto docs = corpus();
            if (!with) std::erase_if(docs, [](auto& d) { return d.doc.id == "MD-ENG-020"; });
            return Index::build(std::move(docs), o.dim(), o.modelDigest(), pool);
        });
    };
    for (int i = 0; i < 25; ++i) {
        store(i % 2 == 1);
        CHECK(status() == (i % 2 == 1 ? 200 : 404));
        other.updatePolicy([&](Policy& p) { p.setDisabled("alex.kim", i % 2 == 1); });
    }
    store(true);
    const Bytes good = readFile(s.dir / "index.vault");
    Bytes bad = good;
    bad[bad.size() / 2] ^= 1;
    bad[0] ^= 1;  // another nonce, so that it counts as a change
    writeFileAtomic(s.dir / "index.vault", bad);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(status() == 500);
    writeFileAtomic(s.dir / "index.vault", good);
    CHECK(status() == 200);
}

TEST_CASE("sessions end after a while, and cookies can be limited to HTTPS") {
    ServerOptions opt;
    opt.secureCookie = true;
    opt.idleLimit = std::chrono::seconds(1);
    Running s(opt);
    Browser b(s);
    CHECK(b.login("maya.chen")->get_header_value("Set-Cookie").find("; Secure") != std::string::npos);
    CHECK(json::parse(b.get("/api/me")->body)["user"] == "maya.chen");
    std::this_thread::sleep_for(std::chrono::milliseconds(2200));
    CHECK(json::parse(b.get("/api/me")->body)["user"] == nullptr);

    opt.idleLimit = std::chrono::hours(1);
    opt.sessionLimit = std::chrono::seconds(1);
    Running t(opt);
    Browser c(t);
    c.login("maya.chen");
    for (int i = 0; i < 4; ++i) {  // being busy does not prolong it
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        c.get("/api/me");
    }
    CHECK(json::parse(c.get("/api/me")->body)["user"] == nullptr);
}

TEST_CASE("a person has at most ten sessions, and the oldest one ends") {
    Running s;
    std::vector<Browser> mine(11, Browser(s));
    Browser other(s);
    REQUIRE(other.login("priya.nair")->status == 200);
    for (auto& b : mine) REQUIRE(b.login("maya.chen")->status == 200);
    const auto user = [](Browser& b) { return json::parse(b.get("/api/me")->body)["user"]; };
    CHECK(user(mine[0]) == nullptr);
    for (size_t i = 1; i < mine.size(); ++i) CHECK(user(mine[i]) != nullptr);
    CHECK(user(other) != nullptr);
}

TEST_CASE("idle connections do not hold up others") {
    Running s;
    std::vector<std::unique_ptr<httplib::Client>> idle;
    for (int i = 0; i < 60; ++i) {
        idle.push_back(std::make_unique<httplib::Client>("127.0.0.1", s.port));
        idle.back()->set_keep_alive(true);
        REQUIRE(idle.back()->Get("/style.css"));
    }
    const auto start = std::chrono::steady_clock::now();
    CHECK(Browser(s).get("/api/me")->status == 200);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(900));
}

TEST_CASE("two servers never share a port") {
    Running s;
    ServerOptions opt;
    opt.port = s.port;
    std::function<void()> stop;
    opt.onStopper = [&](auto f) { stop = f; };
    opt.onReady = [&](int) { std::thread(stop).detach(); };  // only if it wrongly starts
    CHECK_THROWS_AS(serve(*s.vault, model(), s.pool, opt), Error);
}

TEST_CASE("stopping the server is safe at any moment") {
    TempDir t;
    Vault::create(t.path / "v", kPass, model()->digest(), model()->dim(), kFastKdf);
    Vault v(t.path / "v", kPass);
    ThreadPool pool(1);
    std::function<void()> late;
    for (int i = 0; i < 30; ++i) {
        std::function<void()> stop;
        std::atomic<bool> ready{false};
        ServerOptions opt;
        opt.port = 0;
        opt.onStopper = [&](auto s) { stop = s; };
        opt.onReady = [&](int) { ready = true; };
        std::thread th([&] { serve(v, model(), pool, opt); });
        while (!ready) std::this_thread::yield();
        if (i % 2) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        stop();
        stop();
        th.join();
        late = stop;
    }
    late();  // after the server is gone
}

TEST_CASE("cross-site and malformed requests are refused") {
    Running s;
    Browser b(s);
    b.login("maya.chen");
    auto with = [&](const char* k, const char* v) {
        Browser x = b;
        x.headers.emplace(k, v);
        return x.post("/api/search", {{"query", "password"}})->status;
    };
    CHECK(with("Host", "evil.example") == 421);  // DNS rebinding
    CHECK(with("Origin", "http://evil.example") == 403);
    CHECK(with("Origin", "null") == 403);
    CHECK(b.post("/api/search", {{"query", "x"}}, "text/plain")->status == 403);
    CHECK(b.post("/api/search", {{"query", std::string(100000, 'a')}})->status == 413);
    CHECK(b.post("/api/search", {{"query", std::string(3000, 'a')}})->status == 400);
    CHECK(b.post("/api/search", {{"query", 5}})->status == 400);
    CHECK(b.post("/api/search", json::array())->status == 400);
    CHECK(b.post("/api/search", {{"query", "x"}, {"mode", "sql"}})->status == 400);
    CHECK(b.post("/api/search", {{"query", "<script>alert(1)</script> ' OR 1=1 --"}})->status == 200);
    auto page = b.get("/");
    CHECK(page->get_header_value("Content-Security-Policy").find("default-src 'none'") != std::string::npos);
    CHECK(page->get_header_value("X-Content-Type-Options") == "nosniff");
}

TEST_CASE("the audit log is for auditors, and records who asked what") {
    Running s;
    Browser maya(s), alex(s);
    maya.login("maya.chen", "not the password");
    maya.login("nobody.here", "not the password");
    maya.login("maya.chen");
    maya.post("/api/search", {{"query", "zebra crossing"}});
    maya.post("/api/document", {{"id", "MD-LEG-070"}});
    CHECK(maya.get("/api/audit")->status == 404);
    alex.login("alex.kim");
    auto j = json::parse(alex.get("/api/audit")->body);
    CHECK(j["status"]["intact"] == true);
    bool search = false, refused = false;
    std::multiset<std::string> failed;
    for (auto& r : j["records"]) {
        if (r["action"] == "login.failed") failed.insert(r["actor"].get<std::string>());
        search |= r["actor"] == "maya.chen" && r["action"] == "search" && r["detail"]["query"] == "zebra crossing";
        refused |= r["action"] == "document.refused" && r["detail"]["id"] == "MD-LEG-070" && r["detail"]["exists"] == true;
    }
    CHECK(search);
    CHECK(refused);
    CHECK(failed == std::multiset<std::string>{"(unknown or disabled)", "maya.chen"});
}

TEST_CASE("if the audit log cannot be trusted, nothing is released") {
    Running s;
    Browser b(s);
    b.login("maya.chen");
    fs::remove(s.dir / "audit.head");
    auto r = b.post("/api/search", {{"query", "password"}});
    CHECK(r->status == 500);
    CHECK(r->body.find("MD-") == std::string::npos);
    CHECK(b.post("/api/document", {{"id", "MD-POL-001"}})->status == 500);
}
TEST_SUITE_END();
