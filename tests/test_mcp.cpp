// Search for AI assistants: the protocol in both of its forms, and that rights hold.
#include <condition_variable>
#include <ctime>

#include "helpers.hpp"
#include "httplib.h"
#include "mcp.hpp"
#include "text.hpp"

using nlohmann::json;

TEST_SUITE_BEGIN("mcp");

namespace {
struct Assistant {
    ThreadPool pool{4};
    std::shared_ptr<const SearchEngine> engine = std::make_shared<const SearchEngine>(model(), Index::build(corpus(), model()->dim(), model()->digest(), pool), pool);
    Policy policy = demoPolicy();
    std::string user = "maya.chen";
    std::vector<std::pair<std::string, json>> logged;
    Mcp mcp;

    Mcp::Answer raw(const std::string& message, const Mcp::Headers* headers = nullptr) {
        return mcp.answer(message, [&] { return Mcp::Caller{policy.actAs(user), engine}; },
                          [&](const AccessContext&, const char* action, const json& detail) { logged.emplace_back(action, detail); }, headers);
    }
    json send(const std::string& method, json params = json::object(), bool modern = true) {
        if (modern) params["_meta"] = {{"io.modelcontextprotocol/protocolVersion", "2026-07-28"}, {"io.modelcontextprotocol/clientCapabilities", json::object()}};
        return json::parse(raw(json{{"jsonrpc", "2.0"}, {"id", 7}, {"method", method}, {"params", params}}.dump()).message);
    }
    json use(const char* tool, const json& arguments) { return send("tools/call", {{"name", tool}, {"arguments", arguments}})["result"]; }
};

std::vector<std::string> ids(const json& result) {
    std::vector<std::string> out;
    for (auto& r : result["structuredContent"]["results"]) out.push_back(r["id"]);
    return out;
}
}  // namespace

TEST_CASE("an assistant can connect in the current and the earlier way") {
    Assistant a;
    const json found = a.send("server/discover")["result"];
    CHECK(found["supportedVersions"] == json::array({"2026-07-28"}));
    CHECK(found["resultType"] == "complete");
    CHECK(found["_meta"]["io.modelcontextprotocol/serverInfo"]["name"] == "vaultsearch");
    CHECK(found["capabilities"].contains("tools"));
    CHECK(found["ttlMs"].is_number());

    const auto start = [&](const char* version) { return a.send("initialize", {{"protocolVersion", version}, {"capabilities", json::object()}, {"clientInfo", {{"name", "t"}, {"version", "1"}}}}, false)["result"]; };
    CHECK(start("2025-06-18")["protocolVersion"] == "2025-06-18");
    CHECK(start("1999-01-01")["protocolVersion"] == "2025-11-25");
    CHECK_FALSE(start("2025-06-18").contains("resultType"));
    CHECK(a.raw(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").message.empty());
    CHECK(a.send("ping", json::object(), false)["result"] == json::object());

    for (bool modern : {true, false}) {
        const json tools = a.send("tools/list", json::object(), modern)["result"]["tools"];
        REQUIRE(tools.size() == 2);
        for (auto& t : tools) {
            CHECK(t["inputSchema"]["type"] == "object");
            CHECK(t["inputSchema"]["required"].is_array());
            CHECK(t["annotations"]["readOnlyHint"] == true);
        }
    }
}

TEST_CASE("mistakes of a client get the errors of the protocol") {
    Assistant a;
    const auto code = [&](const std::string& message, const Mcp::Headers* h = nullptr) {
        const auto r = a.raw(message, h);
        return std::pair{json::parse(r.message)["error"]["code"].get<int>(), r.status};
    };
    CHECK(code("{") == std::pair{-32700, 400});
    CHECK(code("[]") == std::pair{-32600, 400});
    CHECK(code("7") == std::pair{-32600, 400});
    CHECK(code(R"({"id":1,"method":"ping"})") == std::pair{-32600, 400});
    CHECK(code(R"({"jsonrpc":"2.0","id":null,"method":"ping"})") == std::pair{-32600, 400});
    CHECK(code(R"({"jsonrpc":"2.0","id":1.5,"method":"ping"})") == std::pair{-32600, 400});
    CHECK(code(R"({"jsonrpc":"2.0","id":1,"method":3})") == std::pair{-32600, 400});
    CHECK(code(R"({"jsonrpc":"2.0","id":1,"method":"ping","params":[]})") == std::pair{-32602, 400});
    CHECK(code(R"({"jsonrpc":"2.0","id":1,"method":"nope"})") == std::pair{-32601, 200});
    CHECK(code(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"nope"}})") == std::pair{-32602, 200});
    CHECK(code(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":{}}})") == std::pair{-32602, 200});
    const auto modern = [](const std::string& method, const std::string& more = "", const std::string& version = "2026-07-28") {
        return R"({"jsonrpc":"2.0","id":"x","method":")" + method + R"(","params":{)" + more + R"("_meta":{"io.modelcontextprotocol/protocolVersion":")" + version +
               R"(","io.modelcontextprotocol/clientCapabilities":{}}}})";
    };
    CHECK(code(modern("tools/list", "", "2030-01-01")) == std::pair{-32022, 400});
    CHECK(code(modern("initialize")) == std::pair{-32601, 404});
    CHECK(code(R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28"}}})") == std::pair{-32602, 400});
    // Over HTTP the headers must agree with the message.
    const Mcp::Headers right{"2026-07-28", "tools/list", ""}, otherMethod{"2026-07-28", "tools/call", ""}, none{"", "", ""}, old{"2025-11-25", "", ""}, odd{"1.0", "", ""};
    CHECK(a.raw(modern("tools/list"), &right).status == 200);
    for (auto* h : {&otherMethod, &none, &old}) CHECK(code(modern("tools/list"), h) == std::pair{-32020, 400});
    const Mcp::Headers otherName{"2026-07-28", "tools/call", "read_document"};
    CHECK(code(modern("tools/call", R"("name":"search_documents","arguments":{"query":"x"},)"), &otherName) == std::pair{-32020, 400});
    CHECK(a.raw(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})", &old).status == 200);
    CHECK(a.raw(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})", &none).status == 200);
    CHECK(code(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})", &odd) == std::pair{-32022, 400});
    CHECK(code(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})", &right) == std::pair{-32602, 400});
    CHECK(code(R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{"x":)" + std::string(100000, '[') + std::string(100000, ']') + "}}") == std::pair{-32600, 400});
    CHECK(a.raw(R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{"x":")" + std::string(1000, '[') + R"("}})").status == 200);
    CHECK(a.logged.empty());

    // Damaged messages get an answer or silence, never an exception.
    std::mt19937 rng(9);
    const std::string whole[] = {modern("tools/list"), modern("tools/call", R"("name":"read_document","arguments":{"id":"MD-SEC-044","from":0},)"), modern("server/discover"),
                                 R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{}}})"};
    const std::string bits = "{}[]\",:0-9.eE\\u\x80\xff nulltrue";
    for (int i = 0; i < 20000; ++i) {
        std::string m = whole[rng() % 4];
        for (size_t n = 1 + rng() % 4; n; --n) {
            const size_t at = rng() % m.size();
            if (rng() % 3 == 0) m.erase(at, 1 + rng() % 9);
            else if (rng() % 2) m[at] = bits[rng() % bits.size()];
            else m.insert(at, 1, bits[rng() % bits.size()]);
            if (m.empty()) m = "x";
        }
        const auto r = a.raw(m, i % 2 ? &right : nullptr);
        if (r.message.empty() || !json::parse(r.message, nullptr, false).is_object()) REQUIRE(r.message.empty());
        REQUIRE(r.message.find('\n') == std::string::npos);
    }
}

TEST_CASE("an assistant finds what the person may read, and nothing else") {
    Assistant a;
    const json q = {{"query", "are we buying another company"}, {"limit", 10}};
    a.user = "victoria.reyes";
    const json hers = a.use("search_documents", q);
    CHECK(hers["isError"] == false);
    CHECK(hers["structuredContent"]["strong_match"] == true);
    REQUIRE(!ids(hers).empty());
    CHECK(ids(hers)[0] == "MD-LEG-070");
    CHECK(json::parse(hers["content"][0]["text"].get<std::string>()) == hers["structuredContent"]);
    const json first = hers["structuredContent"]["results"][0];
    const json text = a.use("read_document", {{"id", "MD-LEG-070"}})["structuredContent"];
    const std::string passage = first["passage"];
    CHECK(text["text"].get<std::string>().substr(first["at"], passage.size()) == passage);
    CHECK_FALSE(text.contains("next"));

    a.user = "sam.okafor";
    const json his = a.use("search_documents", q);
    const auto all = ids(his);
    CHECK(std::find(all.begin(), all.end(), "MD-LEG-070") == all.end());
    // The same words for a document that is hidden and for one that does not exist.
    const json hidden = a.use("read_document", {{"id", "MD-LEG-070"}}), missing = a.use("read_document", {{"id", "MD-LEG-999"}});
    CHECK(hidden["isError"] == true);
    CHECK(hidden == missing);
    CHECK(a.logged.back().first == "document.refused");

    // The answer is the one of an index that never had the documents hidden from him.
    std::vector<EmbeddedDocument> readable;
    const auto sam = a.policy.actAs("sam.okafor");
    for (auto& d : corpus())
        if (sam.canRead(d.doc.acl)) readable.push_back(d);
    REQUIRE(readable.size() < corpus().size());
    a.engine = std::make_shared<const SearchEngine>(model(), Index::build(readable, model()->dim(), model()->digest(), a.pool), a.pool);
    CHECK(a.use("search_documents", q) == his);

    a.policy.setDisabled("sam.okafor", true);
    CHECK(a.use("search_documents", q)["isError"] == true);
}

TEST_CASE("an assistant hears what was wrong with its arguments, and reads long documents in parts") {
    Assistant a;
    for (const json& bad : {json::object(), json{{"query", 5}}, json{{"query", "  "}}, json{{"query", std::string(3000, 'a')}}, json{{"query", "x"}, {"limit", 0}},
                            json{{"query", "x"}, {"limit", 21}}, json{{"query", "x"}, {"limit", -1}}, json{{"query", "x"}, {"limit", 2.5}}, json{{"query", "x"}, {"limit", "5"}}}) {
        CAPTURE(bad.dump());
        const json r = a.use("search_documents", bad);
        CHECK(r["isError"] == true);
        CHECK(!r["content"][0]["text"].get<std::string>().empty());
    }
    Document d;
    d.id = d.title = "long";
    d.acl = {Level::Public, {"*"}, {}};
    for (int i = 0; i < 1500; ++i) d.text += "Line " + std::to_string(i) + " costs 5 \xE2\x82\xAC" + (i % 40 == 39 ? "\f" : i % 3 ? "\n" : "");
    ThreadPool pool(2);
    a.engine = std::make_shared<const SearchEngine>(model(), Index::build(embedAll({d}, *model(), pool), model()->dim(), model()->digest(), pool), pool);
    std::string all;
    size_t parts = 0;
    for (json from = 0; !from.is_null(); ++parts) {
        const json part = a.use("read_document", {{"id", "long"}, {"from", from}})["structuredContent"];
        const std::string some = part["text"];
        CHECK(some.size() <= 20000);
        CHECK(uni::isValidUtf8(some));
        all += some;
        from = part.value("next", json());
    }
    std::replace(d.text.begin(), d.text.end(), '\f', '\n');
    CHECK(all == d.text);
    CHECK(parts > 1);
    CHECK(a.use("read_document", {{"id", "long"}, {"from", d.text.size() + 1}})["isError"] == true);
    const json inside = a.use("read_document", {{"id", "long"}, {"from", d.text.find("\xE2\x82\xAC") + 1}});
    CHECK(inside["structuredContent"]["text"].get<std::string>().starts_with("Line 1 "));

    size_t refused = 0;
    for (size_t i = 0; i < Mcp::kPerMinute + 5; ++i) refused += a.use("read_document", {{"id", "none"}})["content"][0]["text"].get<std::string>().starts_with("Too many");
    CHECK(refused > 0);
}

TEST_CASE("over HTTP a token stands for the person until it ends") {
    TempDir tmp;
    ThreadPool pool{2};
    Vault::create(tmp.path / "v", kPass, model()->digest(), model()->dim(), kFastKdf);
    Vault vault(tmp.path / "v", kPass);
    std::string maya, sam, late;
    const auto now = static_cast<int64_t>(std::time(nullptr));
    vault.updatePolicy([&](Policy& p) {
        addDemoPolicy(p);
        maya = p.addToken("maya.chen", "", now + 1000), sam = p.addToken("sam.okafor", "", now + 1000), late = p.addToken("maya.chen", "", now - 1);
    });
    vault.updateIndex(pool, [&](const Index& o) { return Index::build(corpus(), o.dim(), o.modelDigest(), pool); });
    std::mutex m;
    std::condition_variable cv;
    std::function<void()> stop;
    int port = 0;
    ServerOptions opt;
    opt.port = 0;
    opt.onStopper = [&](auto s) { stop = s; };
    opt.onReady = [&](int p) {
        std::lock_guard lk(m);
        port = p;
        cv.notify_all();
    };
    std::thread thread([&] { serve(vault, model(), pool, opt); });
    {
        std::unique_lock lk(m);
        cv.wait(lk, [&] { return port != 0; });
    }
    httplib::Client c("127.0.0.1", port);
    c.set_read_timeout(60);
    for (int i = 0; i < 100 && !c.Get("/"); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const auto post = [&](const std::string& token, const json& body, httplib::Headers more = {}) {
        if (!token.empty()) more.emplace("Authorization", "Bearer " + token);
        return c.Post("/mcp", more, body.dump(), "application/json");
    };
    const json search = {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", {{"name", "search_documents"}, {"arguments", {{"query", "VULN-318"}}}}}};
    const auto found = [&](const std::string& token) { return ids(json::parse(post(token, search)->body)["result"]); };
    CHECK(found(maya).at(0) == "MD-SEC-044");
    const auto his = found(sam);
    CHECK(std::find(his.begin(), his.end(), "MD-SEC-044") == his.end());
    std::string changed = maya;
    changed.back() = changed.back() == '0' ? '1' : '0';
    for (const std::string& bad : {std::string(), late, changed, maya.substr(4), std::string("vst_"), std::string(kDemoPassword)}) {
        const auto r = post(bad, search);
        CHECK(r->status == 401);
        CHECK(r->get_header_value("WWW-Authenticate") == "Bearer");
    }
    CHECK(post(maya, search, {{"Origin", "https://evil.example"}})->status == 403);
    CHECK(post(maya, search, {{"Host", "evil.example"}})->status == 421);
    CHECK(c.Get("/mcp", httplib::Headers{{"Authorization", "Bearer " + maya}})->status == 405);
    const std::string hello = R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}})";
    CHECK(c.Post("/mcp", httplib::Headers{{"Authorization", "bearer " + maya}}, hello, "application/json")->status == 200);
    CHECK(c.Post("/mcp", httplib::Headers{{"Authorization", "Basic " + maya}}, hello, "application/json")->status == 401);
    const auto note = post(maya, {{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}});
    CHECK(note->status == 202);
    CHECK(note->body.empty());
    // A token is for the assistant only: the page and its other addresses do not take it.
    CHECK(c.Post("/api/search", httplib::Headers{{"Authorization", "Bearer " + maya}}, R"({"query":"VULN-318"})", "application/json")->status == 401);
    CHECK(c.Get("/api/audit", httplib::Headers{{"Authorization", "Bearer " + maya}})->status == 401);

    std::string log;
    vault.audit().verify([&](const std::string& r) { log += r + "\n"; });
    CHECK(log.find("\"by\":\"assistant\"") != std::string::npos);
    CHECK(log.find(maya) == std::string::npos);
    // Less clearance counts at once, and a new password ends the token.
    vault.updatePolicy([](Policy& p) { p.setAccess("maya.chen", Level::Public, std::nullopt); });
    const auto less = found(maya);
    CHECK(std::find(less.begin(), less.end(), "MD-SEC-044") == less.end());
    vault.updatePolicy([](Policy& p) { p.setPassword("maya.chen", "a new and long password"); });
    CHECK(post(maya, search)->status == 401);
    stop();
    thread.join();
}

TEST_SUITE_END();
