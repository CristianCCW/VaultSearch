// Local web interface. Binds to loopback only; put a TLS reverse proxy in front for a network.
#include <algorithm>
#include <chrono>
#include <deque>
#include <map>
#include <mutex>

#include "app.hpp"
#include "evidence.hpp"
#include "personal.hpp"
#include "httplib.h"
#include "json.hpp"
#include "web_assets.hpp"

using nlohmann::json;
using Clock = std::chrono::steady_clock;
using WallClock = std::chrono::system_clock;
using namespace std::chrono_literals;

namespace vs {
namespace {

constexpr size_t kMaxSessionsPerUser = 10;
constexpr int kFreeFailures = 5;
constexpr size_t kMaxResults = 50;

class Sessions {
public:
    Sessions(std::chrono::seconds idle, std::chrono::seconds total) : idleLimit_(idle), sessionLimit_(total) {}
    std::string create(const AccessContext& who) {
        std::array<uint8_t, 32> raw;
        randomBytes(raw);
        std::string token = toHex(raw);
        std::lock_guard lk(m_);
        prune();
        size_t mine = 0;
        auto oldest = map_.end();
        for (auto it = map_.begin(); it != map_.end(); ++it) {
            if (it->second.user != who.user()) continue;
            ++mine;
            if (oldest == map_.end() || it->second.started < oldest->second.started) oldest = it;
        }
        if (mine >= kMaxSessionsPerUser) map_.erase(oldest);
        map_[blake2b(token)] = {who.user(), who.credentialEpoch(), Clock::now(), Clock::now(), WallClock::now(), WallClock::now()};
        return token;
    }
    std::optional<std::pair<std::string, uint64_t>> touch(const std::string& token) {
        std::lock_guard lk(m_);
        prune();
        auto it = map_.find(blake2b(token));  // only digests are stored, so lookup time says nothing useful
        if (it == map_.end()) return std::nullopt;
        it->second.lastUsed = Clock::now();
        it->second.lastUsedWall = WallClock::now();
        return std::pair{it->second.user, it->second.epoch};
    }
    void drop(const std::string& token) {
        std::lock_guard lk(m_);
        map_.erase(blake2b(token));
    }

private:
    struct Session {
        std::string user;
        uint64_t epoch = 0;
        Clock::time_point started, lastUsed;
        WallClock::time_point startedWall, lastUsedWall;  // the other clock may stand still while a laptop sleeps
    };
    void prune() {
        const auto now = Clock::now();
        const auto wall = WallClock::now();
        std::erase_if(map_, [&](auto& kv) {
            const Session& s = kv.second;
            return now - s.lastUsed > idleLimit_ || now - s.started > sessionLimit_ || wall - s.lastUsedWall > idleLimit_ ||
                   wall - s.startedWall > sessionLimit_;
        });
    }
    std::mutex m_;
    std::map<Digest, Session> map_;
    const std::chrono::seconds idleLimit_, sessionLimit_;
};

// Slows password guessing. Names fall into a fixed table by keyed hash: memory stays bounded,
// flooding it with junk names cannot push out a real one, and unknown names behave the same.
class LoginThrottle {
public:
    bool blocked(const std::string& name) {
        std::lock_guard lk(m_);
        return Clock::now() < slot(name).until;
    }
    void failed(const std::string& name) {
        std::lock_guard lk(m_);
        auto now = Clock::now();
        Entry& e = slot(name);
        if (now - e.last > 24h) e.count = 0;
        e.last = now;
        if (++e.count >= kFreeFailures) e.until = now + 30s * (1 << std::min(e.count - kFreeFailures, 5));
    }
    void succeeded(const std::string& name) {
        std::lock_guard lk(m_);
        slot(name) = {};
    }

private:
    struct Entry {
        int count = 0;
        Clock::time_point until{}, last{};
    };
    Entry& slot(const std::string& name) {
        SecretKey h = key_.derive(name);
        return table_[static_cast<size_t>(h.data()[0] | (h.data()[1] << 8)) % table_.size()];
    }
    std::mutex m_;
    const SecretKey key_ = SecretKey::random();
    std::vector<Entry> table_ = std::vector<Entry>(8192);
};

struct Snapshot {
    std::string policyVersion, indexVersion;
    std::shared_ptr<const Policy> policy;
    std::shared_ptr<const SearchEngine> engine;
};

class App {
public:
    App(Vault& vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt)
        : vault_(vault), model_(std::move(model)), pool_(pool), opt_(opt) {
        snapshot();
    }

    void routes(httplib::Server& s) {
        s.set_pre_routing_handler([this](const httplib::Request& q, httplib::Response& r) { return guard(q, r); });
        s.set_exception_handler([](const httplib::Request&, httplib::Response& r, std::exception_ptr) {
            fail(r, 500, "The request could not be completed.");  // details stay on the server
        });
        for (const WebAsset& a : webAssets())
            s.Get(a.path, [a](const httplib::Request&, httplib::Response& r) {
                r.set_content(std::string(a.data, a.size), a.type);
            });
        s.Get("/api/demo", [this](const httplib::Request&, httplib::Response& r) {
            json users = json::array();
            if (opt_.demo)
                for (auto& u : demoUsers()) users.push_back({{"name", u.name}, {"display", u.display}, {"title", u.title}});
            send(r, {{"personal",personal()}, {"enabled", opt_.demo}, {"users", users}, {"password", opt_.demo ? kDemoPassword : ""}});
        });
        if (personal()) {
            s.Post("/api/personal/start", [this](const httplib::Request& q, httplib::Response& r) {
                auto j = body(q);
                auto code = j ? text(*j, "code") : std::nullopt;
                std::lock_guard lk(loginMutex_);
                if (!code || opt_.launchDigest.empty() || toHex(blake2b(*code)) != opt_.launchDigest)
                    return fail(r, 401, "Reopen the personal launcher.");
                opt_.launchDigest.clear();
                auto who = PersonalLibrary::reader();
                r.set_header("Set-Cookie", cookie(sessions_.create(who), static_cast<long>(opt_.sessionLimit.count())));
                send(r, describe(who));
            });
            s.Post("/api/library", [this](const httplib::Request& q, httplib::Response& r) {
                if (!user(q)) return fail(r, 401, "Reopen the personal launcher.");
                auto j = body(q);
                if (!j) return fail(r, 400, "Missing action.");
                auto action = text(*j,"action").value_or("");
                if (action == "progress" || action == "cancel") {
                    std::lock_guard guard(progress_.lock);
                    if (action == "cancel" && progress_.phase != "Saving" && progress_.phase != "Idle")
                        progress_.cancel = true;
                    return send(r,json{{"phase",progress_.phase},{"done",progress_.done},
                                       {"total",progress_.total},{"cancel",progress_.cancel}});
                }
                std::unique_lock lk(libraryMutex_, std::try_to_lock);
                if (!lk) return fail(r,409,"A library operation is already running.");
                try {
                    send(r, PersonalLibrary{opt_.personalRoot,&progress_}.manage(vault_, *model_, pool_,
                        action,text(*j,"id").value_or("")));
                } catch (const std::exception&) {
                    fail(r, 409, "Could not finish. Check the connection, folder access and available space, then refresh.");
                }
                std::lock_guard guard(progress_.lock);
                progress_.phase = "Idle";
                progress_.cancel = false;
            });
        }
        s.Post("/api/login", [this](const httplib::Request& q, httplib::Response& r) { login(q, r); });
        s.Post("/api/logout", [this](const httplib::Request& q, httplib::Response& r) {
            if (auto who = user(q)) vault_.audit().append(who->user(), "logout");
            sessions_.drop(token(q));
            r.set_header("Set-Cookie", cookie("", 0));
            send(r, json::object());
        });
        s.Get("/api/me", [this](const httplib::Request& q, httplib::Response& r) {
            auto who = user(q);
            send(r, who ? describe(*who) : json{{"user", nullptr}});
        });
        s.Post("/api/search", [this](const httplib::Request& q, httplib::Response& r) { search(q, r); });
        s.Post("/api/document", [this](const httplib::Request& q, httplib::Response& r) { document(q, r); });
        s.Get("/api/audit", [this](const httplib::Request& q, httplib::Response& r) { audit(q, r); });
    }

    void setPort(int port) {
        cookie_ += "_" + std::to_string(port);  // browsers share cookies between the ports of a computer
        for (const char* h : {"127.0.0.1", "localhost", "[::1]"}) hosts_.push_back(std::string(h) + ":" + std::to_string(port));
        hosts_.insert(hosts_.end(), opt_.allowedHosts.begin(), opt_.allowedHosts.end());
    }

private:
    static void send(httplib::Response& r, const json& j) {
        r.set_content(j.dump(-1, ' ', false, json::error_handler_t::replace), "application/json");
    }
    static void fail(httplib::Response& r, int status, const char* message) {
        r.status = status;
        send(r, {{"error", message}});
    }

    httplib::Server::HandlerResponse guard(const httplib::Request& q, httplib::Response& r) {
        using R = httplib::Server::HandlerResponse;
        r.set_header("Content-Security-Policy",
                     "default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; img-src 'self' data:; "
                     "base-uri 'none'; form-action 'none'; frame-ancestors 'none'");
        r.set_header("X-Content-Type-Options", "nosniff");
        r.set_header("Referrer-Policy", "no-referrer");
        r.set_header("Cross-Origin-Resource-Policy", "same-origin");
        r.set_header("Cross-Origin-Opener-Policy", "same-origin");
        r.set_header("Cache-Control", "no-store");
        // A foreign Host means DNS rebinding: a web page trying to reach this local server.
        std::string host = q.get_header_value("Host");
        if (std::find(hosts_.begin(), hosts_.end(), host) == hosts_.end()) {
            fail(r, 421, "Unrecognized host.");
            return R::Handled;
        }
        if (q.method == "POST") {
            // Cross-site forms cannot send JSON, and cross-site scripts cannot hide their Origin.
            std::string type = q.get_header_value("Content-Type"), origin = q.get_header_value("Origin");
            bool sameOrigin = origin.empty() || origin == "http://" + host || origin == "https://" + host;
            if (!type.starts_with("application/json") || !sameOrigin) {
                fail(r, 403, "Request refused.");
                return R::Handled;
            }
        } else if (q.method != "GET" && q.method != "HEAD") {
            fail(r, 405, "Method not allowed.");
            return R::Handled;
        }
        return R::Unhandled;
    }

    // Reloads when another process changed the vault. If that fails, requests fail: serving
    // from an old policy could honour rights that were just revoked.
    std::shared_ptr<const Snapshot> snapshot() {
        std::lock_guard lk(snapMutex_);
        std::string pv = vault_.policyVersion(), iv = vault_.indexVersion();
        if (snap_ && snap_->policyVersion == pv && snap_->indexVersion == iv) return snap_;
        auto next = std::make_shared<Snapshot>();
        next->policyVersion = pv;
        next->indexVersion = iv;
        next->policy = snap_ && snap_->policyVersion == pv ? snap_->policy
                                                           : std::make_shared<const Policy>(vault_.loadPolicy());
        next->engine = snap_ && snap_->indexVersion == iv
                           ? snap_->engine
                           : std::make_shared<const SearchEngine>(model_, vault_.loadIndex(pool_), pool_);
        snap_ = next;
        return snap_;
    }

    std::string token(const httplib::Request& q) const {
        std::string all = q.get_header_value("Cookie"), key = cookie_ + "=";
        for (size_t i = 0; i < all.size();) {
            size_t e = std::min(all.find(';', i), all.size());
            while (i < e && all[i] == ' ') ++i;
            if (all.compare(i, key.size(), key) == 0) return all.substr(i + key.size(), e - i - key.size());
            i = e + 1;
        }
        return {};
    }
    std::string cookie(const std::string& value, long maxAge) const {
        return cookie_ + "=" + value + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=" + std::to_string(maxAge) +
               (opt_.secureCookie ? "; Secure" : "");
    }

    // Current rights of the caller, re-evaluated against the live policy on every request.
    std::optional<AccessContext> user(const httplib::Request& q) {
        std::string t = token(q);
        if (t.size() != 64) return std::nullopt;
        auto s = sessions_.touch(t);
        if (!s) return std::nullopt;
        if (personal()) return PersonalLibrary::reader();
        auto who = snapshot()->policy->resume(s->first, s->second);
        if (!who) sessions_.drop(t);
        return who;
    }

    static std::optional<json> body(const httplib::Request& q) {
        json j = json::parse(q.body, nullptr, false);
        if (!j.is_object()) return std::nullopt;
        return j;
    }
    static std::optional<std::string> text(const json& j, const char* key) {
        auto it = j.find(key);
        if (it == j.end() || !it->is_string()) return std::nullopt;
        return it->get<std::string>();
    }

    static json describe(const AccessContext& who) {
        return {{"user", who.user()},
                {"clearance", levelName(who.clearance())},
                {"roles", who.roles()},
                {"auditor", who.isAuditor()}};
    }

    void login(const httplib::Request& q, httplib::Response& r) {
        auto j = body(q);
        if (personal()) return fail(r, 403, "Use the personal launcher.");
        auto name = j ? text(*j, "user") : std::nullopt, pw = j ? text(*j, "password") : std::nullopt;
        if (!name || !pw || name->size() > 64) return fail(r, 400, "Enter a user name and password.");
        std::optional<AccessContext> who;
        {
            // One password hash at a time bounds the memory an attacker can make us use. The
            // throttle is read inside the lock so that parallel guesses cannot slip past it.
            std::lock_guard lk(loginMutex_);
            if (throttle_.blocked(*name)) return fail(r, 429, "Too many failed attempts. Try again later.");
            who = snapshot()->policy->authenticate(*name, *pw);
            who ? throttle_.succeeded(*name) : throttle_.failed(*name);
        }
        wipe(*pw);
        if (!who) {
            // People type passwords into the name field, so only real account names are logged.
            bool known = true;
            try {
                (void)snapshot()->policy->actAs(*name);
            } catch (const Error&) {
                known = false;
            }
            vault_.audit().append(known ? *name : "(unknown or disabled)", "login.failed");
            return fail(r, 401, "User name or password is incorrect.");
        }
        vault_.audit().append(who->user(), "login");
        sessions_.drop(token(q));
        r.set_header("Set-Cookie", cookie(sessions_.create(*who), static_cast<long>(opt_.sessionLimit.count())));
        send(r, describe(*who));
    }

    void search(const httplib::Request& q, httplib::Response& r) {
        auto who = user(q);
        if (!who) return fail(r, 401, "Sign in first.");
        auto j = body(q);
        auto query = j ? text(*j, "query") : std::nullopt;
        if (!query) return fail(r, 400, "Enter a question.");
        if (query->size() > SearchOptions::kMaxQueryBytes) return fail(r, 400, "The question is too long.");
        SearchOptions opt;
        try {
            opt.mode = parseMode(text(*j, "mode").value_or("hybrid"));
        } catch (const Error&) {
            return fail(r, 400, "Unknown search mode.");
        }
        if (const auto n = j->find("limit"); n != j->end()) {
            if (!n->is_number_unsigned() || *n < 1 || *n > kMaxResults) return fail(r, 400, "Unsupported number of results.");
            opt.limit = n->get<size_t>();
        }
        Glossary::Match match;
        const auto snap = snapshot();
        auto hits = snap->engine->search(*who, *query, opt, &match);

        // Personal hybrid only. A lone incidental word can otherwise keep a
        // document with virtually no semantic support. See tools/dev-personal.py.
        const auto candidates = hits.size();
        if (personal() && opt.mode == Mode::Hybrid) {
            std::erase_if(hits, [](const Hit& h) {
                return h.semantic < 0.12 && h.coverage < 0.15;
            });
        }
        json ids = json::array(), out = json::array();
        const AuthorizedView readable(snap->engine->index(), *who);
        const auto missing = [&](const Hit& h) -> std::string {  // what the best passage visibly lacks
            const Document* d = personal() ? readable.find(h.id) : nullptr;
            return d ? missingEvidence(*query, std::string_view(d->text).substr(h.begin, h.end - h.begin), h.id) : "";
        };
        std::string reason;
        for (auto& h : hits) {
            ids.push_back(h.id);
            json parts = json::array();
            size_t at = 0;
            auto add = [&](size_t b, size_t e, bool mark) {
                if (b < e) parts.push_back({{"text", h.snippet.substr(b, e - b)}, {"mark", mark}});
            };
            for (auto& m : h.highlights) {
                add(at, m.begin, false);
                add(m.begin, m.end, true);
                at = m.end;
            }
            add(at, h.snippet.size(), false);
            out.push_back({{"id", h.id},
                           {"title", h.title},
                           {"source", personal() ? h.id : h.source},
                           {"summary", h.summary},
                           {"classification", levelName(h.level)},
                           {"score", h.score},
                           {"coverage", h.coverage},
                           {"semantic", h.semantic},
                           {"passage", {h.begin, h.end}},
                           {"snippet", parts}});
            if (const std::string lacks = missing(h); !lacks.empty()) {
                out.back()["missing"] = lacks;
                if (out.size() == 1) reason = lacks;
            }
        }
        if (!personal()) vault_.audit().append(who->user(), "search",
                              json{{"query", *query}, {"mode", modeName(opt.mode)}, {"results", ids}}.dump());
        const bool weak = isWeakMatch(hits, match);
        json answer = {{"results", out}, {"filtered", candidates - hits.size()}, {"weak", weak}, {"related", weak ? "" : match.shown()}};
        if (personal()) {
            answer["state"] = hits.empty() || weak ? "none" : reason.empty() ? "strong" : "related";
            answer["reason"] = reason;
        }
        send(r, answer);
    }

    void document(const httplib::Request& q, httplib::Response& r) {
        auto who = user(q);
        if (!who) return fail(r, 401, "Sign in first.");
        auto j = body(q);
        auto id = j ? text(*j, "id") : std::nullopt;
        if (!id || id->size() > kMaxIdBytes) return fail(r, 400, "Missing document id.");
        auto snap = snapshot();
        const Document* d = AuthorizedView(snap->engine->index(), *who).find(*id);
        bool exists = snap->engine->index().containsId(*id);  // always looked up, for equal work
        if (!personal()) vault_.audit().append(who->user(), d ? "document.view" : "document.refused",
                              json{{"id", *id}, {"exists", exists}}.dump());
        // Same answer whether the document is missing or off limits.
        if (!d) return fail(r, 404, "No such document.");
        send(r, {{"id", d->id},
                 {"title", d->title},
                 {"source", personal() ? d->id : d->source},
                 {"summary", d->summary},
                 {"classification", levelName(d->acl.level)},
                 {"text", d->text}});
    }

    void audit(const httplib::Request& q, httplib::Response& r) {
        auto who = user(q);
        if (!who) return fail(r, 401, "Sign in first.");
        if (!who->isAuditor()) return fail(r, 404, "Not found.");
        vault_.audit().append(who->user(), "audit.view");
        std::deque<json> last;
        json status;
        try {
            auto s = vault_.audit().verify([&](const std::string& rec) {
                last.push_back(json::parse(rec));
                if (last.size() > 200) last.pop_front();
            });
            status = {{"intact", true}, {"records", s.records}, {"head", s.head}};
        } catch (const Error& e) {
            status = {{"intact", false}, {"problem", e.what()}};
        }
        json rows = json::array();
        for (auto it = last.rbegin(); it != last.rend(); ++it) rows.push_back(*it);
        send(r, {{"status", status}, {"records", rows}});
    }

    bool personal() const { return !opt_.personalRoot.empty(); }
    LibraryProgress progress_;
    std::mutex libraryMutex_;
    Vault& vault_;
    std::shared_ptr<const Embedder> model_;
    ThreadPool& pool_;
    ServerOptions opt_;
    std::string cookie_ = "vs_session";
    std::vector<std::string> hosts_;
    Sessions sessions_{opt_.idleLimit, opt_.sessionLimit};
    LoginThrottle throttle_;
    std::mutex loginMutex_, snapMutex_;
    std::shared_ptr<const Snapshot> snap_;
};

}  // namespace

void serve(Vault& vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt) {
    App app(vault, std::move(model), pool, opt);
    httplib::Server s;
    s.set_payload_max_length(64 * 1024);
    s.set_read_timeout(5, 0);
    s.set_write_timeout(10, 0);
    s.set_keep_alive_max_count(100);
    // Each connection holds a thread while it is open, so idle ones must not block the others.
    s.set_keep_alive_timeout(1);
    s.new_task_queue = [] { return new httplib::ThreadPool(8, 256); };
    app.routes(s);
    // The library would let a second program listen on the same port and take half of the requests.
    s.set_socket_options([](socket_t sock) {
        const int on = 1;
#ifdef _WIN32
        setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&on), sizeof on);
#else
        setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);  // only skips the wait after a restart
#endif
    });
    int port = opt.port;
    if (port == 0) port = s.bind_to_any_port("127.0.0.1");
    else if (!s.bind_to_port("127.0.0.1", port)) port = opt.anyPortIfBusy ? s.bind_to_any_port("127.0.0.1") : -1;
    if (port < 0) throw Error("cannot listen on port " + std::to_string(opt.port) + "; is it in use? Try --port");
    app.setPort(port);
    // `stop` runs on another thread and must never touch the server after it is gone.
    struct Handle {
        std::mutex m;
        httplib::Server* server;
    };
    auto handle = std::make_shared<Handle>();
    handle->server = &s;
    struct Release {
        std::shared_ptr<Handle> h;
        ~Release() {
            std::lock_guard lk(h->m);
            h->server = nullptr;
        }
    } release{handle};
    if (opt.onStopper)
        opt.onStopper([handle] {
            std::lock_guard lk(handle->m);
            if (handle->server) handle->server->stop();
        });
    if (opt.onReady) opt.onReady(port);
    s.listen_after_bind();
}

}  // namespace vs
