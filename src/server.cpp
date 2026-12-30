// Local web interface. Binds to loopback only; put a TLS reverse proxy in front for a network.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

#include "app.hpp"
#include "evidence.hpp"
#include "mcp.hpp"
#include "personal.hpp"
#include "shared.hpp"
#include "text.hpp"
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

// Whether two answers differ only in marks, capitals or detail, as "14 days" and "up to 14 days."
bool sameWords(std::string_view a, std::string_view b) {
    const auto plain = [](std::string_view s) {
        std::string out = " ";
        for (const Term& t : analyze(s)) out += t.text + " ";
        return out;
    };
    const std::string x = plain(a), y = plain(b);
    return x.find(y) != std::string::npos || y.find(x) != std::string::npos;
}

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
        used_ = true;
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
    bool any() {
        std::lock_guard lk(m_);
        prune();
        return !map_.empty();
    }
    bool used() {
        std::lock_guard lk(m_);
        return used_;
    }
    void clear() {
        std::lock_guard lk(m_);
        map_.clear();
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
    bool used_ = false;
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
    App(std::shared_ptr<Vault> vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt)
        : vault_(std::move(vault)), model_(std::move(model)), pool_(pool), opt_(opt) {
        if (vault_) snapshot();
        if (personal()) watch_ = std::thread([this] { watch(); });
    }
    ~App() {
        {
            std::lock_guard lk(watchMutex_);
            closing_ = true;
        }
        watchWake_.notify_all();
        if (watch_.joinable()) watch_.join();
    }
    // Reads a changed vault as soon as it changes, so that the next person who searches need not wait for it.
    void follow() {
        watch_ = std::thread([this] {
            std::string seen;
            std::unique_lock lk(watchMutex_);
            while (!closing_) {
                lk.unlock();
                try {
                    const auto v = vault();
                    if (const std::string now = v->policyVersion() + v->indexVersion(); now != seen) {
                        seen = now;  // tried once; if it cannot be read, the next request says why
                        (void)snapshot();
                    }
                } catch (const std::exception&) {
                }
                lk.lock();
                watchWake_.wait_for(lk, opt_.watchEvery, [&] { return closing_; });
            }
        });
    }
    void onQuit(std::function<void()> stop) {
        std::lock_guard lk(watchMutex_);
        stop_ = std::move(stop);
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
            s.Post("/api/personal/unlock", [this](const httplib::Request& q, httplib::Response& r) { unlock(q, r); });
            s.Post("/api/personal/lock", [this](const httplib::Request& q, httplib::Response& r) {
                if (!user(q)) return fail(r, 401, "Unlock the library first.");
                std::unique_lock lk(libraryMutex_, std::try_to_lock);
                if (!lk) return fail(r, 409, "Wait for the running import, or cancel it first.");
                lock();
                sessions_.clear();
                r.set_header("Set-Cookie", cookie("", 0));
                send(r, json::object());
            });
            s.Post("/api/personal/quit", [this](const httplib::Request& q, httplib::Response& r) {
                if (isOpen() && !user(q)) return fail(r, 401, "Unlock the library first.");
                {
                    std::lock_guard guard(progress_.lock);  // a save that has begun still finishes
                    if (progress_.phase != "Saving" && progress_.phase != "Idle") progress_.cancel = true;
                }
                send(r, json::object());
                std::lock_guard lk(watchMutex_);
                quitAt_ = Clock::now() + 200ms;  // lets this answer reach the page
                watchWake_.notify_all();
            });
            s.Post("/api/library", [this](const httplib::Request& q, httplib::Response& r) {
                if (!user(q)) return fail(r, 401, "Unlock the library first.");
                if (!isOpen()) return fail(r, 423, "The library is locked.");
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
                    send(r, PersonalLibrary{opt_.personalRoot,&progress_}.manage(*vault(), *model_, pool_,
                        action,text(*j,"id").value_or("")));
                } catch (const std::exception&) {
                    fail(r, 409, "Could not finish. Check the connection, folder access and available space, then refresh.");
                }
                std::lock_guard guard(progress_.lock);
                progress_.phase = "Idle";
                progress_.cancel = false;
            });
        }
        if (opt_.demo) s.Post("/api/demo/compare", [this](const httplib::Request& q, httplib::Response& r) { compare(q, r); });
        s.Post("/api/login", [this](const httplib::Request& q, httplib::Response& r) { login(q, r); });
        s.Post("/api/logout", [this](const httplib::Request& q, httplib::Response& r) {
            if (auto who = user(q); who && isOpen()) vault()->audit().append(who->user(), "logout");
            sessions_.drop(token(q));
            r.set_header("Set-Cookie", cookie("", 0));
            send(r, json::object());
        });
        s.Get("/api/me", [this](const httplib::Request& q, httplib::Response& r) {
            auto who = user(q);
            json me = who ? describe(*who) : json{{"user", nullptr}};
            if (personal()) {
                me["state"] = isOpen() ? "open" : PersonalLibrary::exists(opt_.personalVault) ? "locked" : "new";
                if (who) me["folder"] = PersonalLibrary::folderName(opt_.personalRoot.filename());
            }
            send(r, me);
        });
        s.Post("/api/search", [this](const httplib::Request& q, httplib::Response& r) { search(q, r); });
        s.Post("/api/document", [this](const httplib::Request& q, httplib::Response& r) { document(q, r); });
        if (!personal()) {
            s.Post("/mcp", [this](const httplib::Request& q, httplib::Response& r) { assistant(q, r); });
            s.Get("/mcp", [](const httplib::Request&, httplib::Response& r) { fail(r, 405, "Send messages with POST."); });
        }
        s.Get("/api/audit", [this](const httplib::Request& q, httplib::Response& r) { audit(q, r); });
    }

    void setPort(int port) {
        cookie_ += "_" + std::to_string(port);  // browsers share cookies between the ports of a computer
        for (const char* h : {"127.0.0.1", "localhost", "[::1]"}) hosts_.push_back(std::string(h) + ":" + std::to_string(port));
        hosts_.insert(hosts_.end(), opt_.allowedHosts.begin(), opt_.allowedHosts.end());
    }

private:
    std::shared_ptr<Vault> vault() const {
        std::lock_guard lk(vaultMutex_);
        if (!vault_) throw Error("the library is locked");
        return vault_;
    }
    bool isOpen() const {
        std::lock_guard lk(vaultMutex_);
        return vault_ != nullptr;
    }
    // Drops the key and the decrypted index. A request that is still running keeps its copy until it ends.
    void lock() {
        std::scoped_lock lk(snapMutex_, vaultMutex_);
        snap_.reset();
        vault_.reset();
    }
    // Locks an unattended library, and later ends a process that no longer has a window.
    void watch() {
        std::unique_lock lk(watchMutex_);
        while (!closing_) {
            const auto now = Clock::now();
            const auto quiet = now.time_since_epoch() - Clock::duration(lastRequest_.load());
            if (now >= quitAt_ || (quiet > opt_.quitAfter && !isOpen())) {
                if (stop_) {
                    const auto stop = stop_;
                    lk.unlock();
                    stop();
                    lk.lock();
                }
                quitAt_ = Clock::time_point::max();
                if (closing_) break;
            }
            if (sessions_.used() && isOpen() && !sessions_.any())
                if (std::unique_lock busy(libraryMutex_, std::try_to_lock); busy) lock();
            // Counted from here, not from `now`: a time in the past would keep the mutex and lock out everybody else.
            watchWake_.wait_until(lk, std::min(quitAt_, Clock::now() + opt_.watchEvery));
        }
    }

    void unlock(const httplib::Request& q, httplib::Response& r) {
        auto j = body(q);
        auto pw = j ? text(*j, "passphrase") : std::nullopt;
        if (!pw || pw->size() > 1024) return fail(r, 400, "Enter a passphrase.");
        struct Wipe {
            std::string& s;
            ~Wipe() { wipe(s); }
        } wiping{*pw};
        std::lock_guard lk(loginMutex_);  // one guess at a time, as in login()
        const bool create = !PersonalLibrary::exists(opt_.personalVault);
        // Only the page that the launcher opened may choose the passphrase of a new library.
        if (create && !user(q)) return fail(r, 401, "Start VaultSearch again to set up this library.");
        if (create && pw->size() < Policy::kMinPassword) return fail(r, 400, "Use at least 15 characters.");
        if (throttle_.blocked("personal")) return fail(r, 429, "Too many attempts. Wait a little and try again.");
        std::shared_ptr<Vault> opened;
        try {
            opened = PersonalLibrary::open(opt_.personalVault, *pw, *model_, create);
        } catch (const Error& e) {
            if (create) return fail(r, 409, "The library could not be created. Check free space and access to the program folder.");
            if (std::string_view(e.what()).find("wrong passphrase") == std::string_view::npos)
                return fail(r, 409, "This library cannot be opened. Its files are damaged, were replaced by an older copy, or belong to another version.");
            throttle_.failed("personal");
            return fail(r, 401, "That passphrase does not open this library.");
        }
        throttle_.succeeded("personal");
        // The session comes first: an open library without one looks unattended, and watch() would lock it again.
        const auto who = PersonalLibrary::reader();
        std::string fresh;
        if (!user(q)) fresh = sessions_.create(who);
        if (!isOpen()) {
            {
                std::lock_guard guard(vaultMutex_);
                vault_ = opened;
            }
            try {
                (void)snapshot();
            } catch (const std::exception&) {
                lock();
                if (!fresh.empty()) sessions_.drop(fresh);
                return fail(r, 409, "This library cannot be opened. Its index is damaged or was replaced by an older copy.");
            }
        }
        if (!fresh.empty()) r.set_header("Set-Cookie", cookie(fresh, static_cast<long>(opt_.sessionLimit.count())));
        send(r, describe(who));
    }

    static void send(httplib::Response& r, const json& j) {
        r.set_content(j.dump(-1, ' ', false, json::error_handler_t::replace), "application/json");
    }
    static void fail(httplib::Response& r, int status, const char* message) {
        r.status = status;
        send(r, {{"error", message}});
    }

    httplib::Server::HandlerResponse guard(const httplib::Request& q, httplib::Response& r) {
        using R = httplib::Server::HandlerResponse;
        lastRequest_ = Clock::now().time_since_epoch().count();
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
        const auto vault = this->vault();
        std::string pv = vault->policyVersion(), iv = vault->indexVersion();
        if (snap_ && snap_->policyVersion == pv && snap_->indexVersion == iv) return snap_;
        auto next = std::make_shared<Snapshot>();
        next->policyVersion = pv;
        next->indexVersion = iv;
        next->policy = snap_ && snap_->policyVersion == pv ? snap_->policy
                                                           : std::make_shared<const Policy>(vault->loadPolicy());
        next->engine = snap_ && snap_->indexVersion == iv
                           ? snap_->engine
                           : std::make_shared<const SearchEngine>(model_, vault->loadIndex(pool_), pool_);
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
            vault()->audit().append(known ? *name : "(unknown or disabled)", "login.failed");
            return fail(r, 401, "User name or password is incorrect.");
        }
        vault()->audit().append(who->user(), "login");
        sessions_.drop(token(q));
        r.set_header("Set-Cookie", cookie(sessions_.create(*who), static_cast<long>(opt_.sessionLimit.count())));
        send(r, describe(*who));
    }

    void search(const httplib::Request& q, httplib::Response& r) {
        auto who = user(q);
        if (!who) return fail(r, 401, "Sign in first.");
        if (personal() && !isOpen()) return fail(r, 423, "The library is locked.");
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
        const size_t asked = opt.limit;
        if (personal()) opt.limit = kMaxResults;  // other versions of a result may rank below it
        opt.read = personal();
        auto hits = snap->engine->search(*who, *query, opt, &match);
        const auto nearby = personal() ? hits : std::vector<Hit>{};
        if (hits.size() > asked) hits.resize(asked);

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
            return d ? missingEvidence(*query, std::string_view(d->text).substr(h.begin, h.end - h.begin), h.id, h.margin > 8) : "";
        };
        std::string reason;
        std::vector<std::vector<uint64_t>> outlines;
        for (auto& h : nearby) {
            const Document* d = readable.find(h.id);
            outlines.push_back(PersonalLibrary::outline(d ? d->text : ""));
        }
        const auto modified = [&](const std::string& id) {
            const Document* d = readable.find(id);
            return d ? PersonalLibrary::record(*d).value("modified", "") : "";
        };
        const auto versions = [&](const std::string& id) {  // never says which one is right
            json found = json::array();
            size_t self = 0;
            while (self < nearby.size() && nearby[self].id != id) ++self;
            for (size_t i = 0; i < nearby.size() && self < nearby.size() && found.size() < 4; ++i) {
                if (i == self) continue;
                const double alike = PersonalLibrary::resemblance(outlines[self], outlines[i]);
                if (alike < (PersonalLibrary::versionNames(id, nearby[i].id) ? 0.25 : 0.5)) continue;
                found.push_back({{"id", nearby[i].id}, {"modified", modified(nearby[i].id)},
                                 {"identical", readable.find(id)->text == readable.find(nearby[i].id)->text}});
            }
            return found;
        };
        for (auto& h : hits) {
            ids.push_back(h.id);
            json parts = json::array();
            size_t at = 0;
            auto add = [&](size_t b, size_t e, bool mark, bool answer = false) {
                if (b < e) parts.push_back({{"text", h.snippet.substr(b, e - b)}, {"mark", mark}});
                if (b < e && answer) parts.back()["answer"] = true;
            };
            for (auto& m : h.highlights) {
                add(at, m.begin, false);
                add(m.begin, m.end, true, m.answer);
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
            if (h.read) out.back()["margin"] = std::round(h.margin * 100) / 100;
            if (h.answered()) out.back()["answer"] = {h.answerBegin, h.answerEnd};
            if (h.pages.first) out.back()["pages"] = {h.pages.first, h.pages.last}, out.back()["place"] = h.place;
            if (personal()) {
                out.back()["modified"] = modified(h.id);
                out.back()["versions"] = versions(h.id);
            }
            if (const std::string lacks = missing(h); !lacks.empty()) {
                out.back()["missing"] = lacks;
                if (out.size() == 1) reason = lacks;
            }
        }
        if (!personal()) vault()->audit().append(who->user(), "search",
                              json{{"query", *query}, {"mode", modeName(opt.mode)}, {"results", ids}}.dump());
        // A row that the question names, with a value that fits, is a match however little else the two have in common.
        const bool fits = personal() && !hits.empty() && hits[0].answered() && hits[0].fromRow && reason.empty();
        const bool weak = !fits && isWeakMatch(hits, match);
        json answer = {{"results", out}, {"filtered", candidates - hits.size()}, {"weak", weak}, {"related", weak ? "" : match.shown()}};
        if (personal()) {
            if (!hits.empty() && hits[0].read && !hits[0].answered() && reason.empty()) reason = "No clear answer stands out in the closest passages.";
            answer["state"] = hits.empty() || weak ? "none" : reason.empty() ? "strong" : "related";
            answer["reason"] = reason;
            if (answer["state"] == "strong" && hits[0].answered()) {
                const auto said = [&](const Hit& h) { return readable.find(h.id)->text.substr(h.answerBegin, h.answerEnd - h.answerBegin); };
                const std::string first = said(hits[0]);
                answer["answer"] = first;
                for (auto& v : out[0]["versions"])  // another version of the file may say something else
                    for (auto& h : hits)
                        if (v["id"].get<std::string>() == h.id && h.answered() && !sameWords(first, said(h))) answer["others"].push_back({{"id", h.id}, {"answer", said(h)}});
            }
        }
        send(r, answer);
    }

    // Search for AI assistants. A token stands for the person; the page's cookie does not count here.
    void assistant(const httplib::Request& q, httplib::Response& r) {
        const auto caller = [this, all = q.get_header_value("Authorization")]() -> std::optional<Mcp::Caller> {
            std::string scheme = all.substr(0, 7);
            for (char& c : scheme)
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
            if (scheme != "bearer ") return std::nullopt;
            const auto snap = snapshot();
            auto who = snap->policy->authenticateToken(std::string_view(all).substr(scheme.size()), std::time(nullptr));
            if (!who) return std::nullopt;
            return Mcp::Caller{std::move(*who), snap->engine};
        };
        if (!caller()) {
            r.set_header("WWW-Authenticate", "Bearer");
            return fail(r, 401, "This needs a valid token. Ask for one: vaultsearch user token NAME");
        }
        const Mcp::Headers headers{q.get_header_value("MCP-Protocol-Version"), q.get_header_value("Mcp-Method"), q.get_header_value("Mcp-Name")};
        const auto answer = mcp_.answer(q.body, [&] {
            auto now = caller();
            if (!now) throw Error("This access has ended.");
            return std::move(*now);
        }, [this](const AccessContext& who, const char* action, const json& detail) { vault()->audit().append(who.user(), action, detail.dump()); }, &headers);
        r.status = answer.status;
        if (!answer.message.empty()) r.set_content(answer.message, "application/json");
    }

    // Demo only: one question for two demo people, here and in a design that filters afterwards. It needs no
    // sign-in, because the page already shows the password of these accounts, but it checks that this still works.
    void compare(const httplib::Request& q, httplib::Response& r) {
        auto j = body(q);
        const auto query = j ? text(*j, "query") : std::nullopt;
        if (!query) return fail(r, 400, "Enter a question.");
        if (query->size() > SearchOptions::kMaxQueryBytes) return fail(r, 400, "The question is too long.");
        const std::optional<std::string> names[] = {text(*j, "left"), text(*j, "right")};
        const auto snap = snapshot();
        std::vector<AccessContext> people;
        std::shared_ptr<const SharedIndex> shared;
        {
            std::lock_guard lk(compareMutex_);
            if (demoPolicy_ != snap->policyVersion) {
                demoPeople_.clear();
                for (auto& u : demoUsers())
                    if (auto who = snap->policy->authenticate(u.name, kDemoPassword)) demoPeople_.push_back(*who);
                demoPolicy_ = snap->policyVersion;
            }
            for (auto& name : names)
                for (auto& who : demoPeople_)
                    if (name && who.user() == *name) people.push_back(who);
            if (people.size() != 2) return fail(r, 400, "Choose two demo people.");
            if (!shared_ || sharedVersion_ != snap->indexVersion) {
                shared_ = std::make_shared<const SharedIndex>(model_, snap->engine->index(), pool_);
                sharedVersion_ = snap->indexVersion;
            }
            shared = shared_;
        }
        const auto list = [](const std::vector<Hit>& hits) {
            json out = json::array();
            for (auto& h : hits)
                out.push_back({{"id", h.id}, {"title", h.title}, {"summary", h.summary}, {"classification", levelName(h.level)}, {"score", h.score}});
            return out;
        };
        json out = json::array();
        for (auto& who : people) {
            Glossary::Match match;
            const auto ours = snap->engine->search(who, *query, {}, &match);
            json ids = json::array();
            for (auto& h : ours) ids.push_back(h.id);
            vault()->audit().append(who.user(), "compare", json{{"query", *query}, {"results", ids}}.dump());
            out.push_back({{"user", who.user()},
                           {"clearance", levelName(who.clearance())},
                           {"readable", AuthorizedView(snap->engine->index(), who).docCount()},
                           {"weak", isWeakMatch(ours, match)},
                           {"results", list(ours)},
                           {"filtered", list(shared->search(who, *query))}});
        }
        send(r, {{"documents", snap->engine->index().docCount()}, {"people", out}});
    }

    void document(const httplib::Request& q, httplib::Response& r) {
        auto who = user(q);
        if (!who) return fail(r, 401, "Sign in first.");
        if (personal() && !isOpen()) return fail(r, 423, "The library is locked.");
        auto j = body(q);
        auto id = j ? text(*j, "id") : std::nullopt;
        if (!id || id->size() > kMaxIdBytes) return fail(r, 400, "Missing document id.");
        auto snap = snapshot();
        const Document* d = AuthorizedView(snap->engine->index(), *who).find(*id);
        bool exists = snap->engine->index().containsId(*id);  // always looked up, for equal work
        if (!personal()) vault()->audit().append(who->user(), d ? "document.view" : "document.refused",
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
        vault()->audit().append(who->user(), "audit.view");
        std::deque<json> last;
        json status;
        try {
            auto s = vault()->audit().verify([&](const std::string& rec) {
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
    std::shared_ptr<Vault> vault_;  // empty while a personal library is locked
    mutable std::mutex vaultMutex_;
    std::atomic<Clock::rep> lastRequest_{Clock::now().time_since_epoch().count()};
    std::thread watch_;
    std::mutex watchMutex_;
    std::condition_variable watchWake_;
    std::function<void()> stop_;
    Clock::time_point quitAt_ = Clock::time_point::max();
    bool closing_ = false;
    std::shared_ptr<const Embedder> model_;
    ThreadPool& pool_;
    ServerOptions opt_;
    std::string cookie_ = "vs_session";
    std::vector<std::string> hosts_;
    Sessions sessions_{opt_.idleLimit, opt_.sessionLimit};
    LoginThrottle throttle_;
    Mcp mcp_;
    std::mutex loginMutex_, snapMutex_;
    std::shared_ptr<const Snapshot> snap_;
    std::mutex compareMutex_;  // guards the rest, for compare()
    std::string demoPolicy_, sharedVersion_;
    std::vector<AccessContext> demoPeople_;
    std::shared_ptr<const SharedIndex> shared_;
};

}  // namespace

static void run(std::shared_ptr<Vault> vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt) {
    App app(std::move(vault), std::move(model), pool, opt);
    httplib::Server s;
    s.set_payload_max_length(64 * 1024);
    s.set_read_timeout(5, 0);
    s.set_write_timeout(10, 0);
    s.set_keep_alive_max_count(100);
    // Each connection holds a thread while it is open, so idle ones must not block the others.
    s.set_keep_alive_timeout(1);
    s.new_task_queue = [] { return new httplib::ThreadPool(8, 256); };
    app.routes(s);
    if (opt.personalRoot.empty()) app.follow();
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
    const auto stop = [handle] {
        std::lock_guard lk(handle->m);
        if (handle->server) handle->server->stop();
    };
    app.onQuit(stop);
    if (opt.onStopper) opt.onStopper(stop);
    if (opt.onReady) opt.onReady(port);
    s.listen_after_bind();
}

struct LocalServer::Impl {
    struct Pipe final : httplib::Stream {
        std::string in, out;
        size_t at = 0;
        bool is_readable() const override { return at < in.size(); }
        bool wait_readable() const override { return true; }
        bool wait_writable() const override { return true; }
        ssize_t read(char* to, size_t size) override {
            const size_t n = in.copy(to, size, at);
            at += n;
            return static_cast<ssize_t>(n);
        }
        ssize_t write(const char* from, size_t size) override {
            out.append(from, size);
            return static_cast<ssize_t>(size);
        }
        void get_remote_ip_and_port(std::string& ip, int& port) const override { ip = "127.0.0.1", port = 0; }
        void get_local_ip_and_port(std::string& ip, int& port) const override { ip = "127.0.0.1", port = 0; }
        socket_t socket() const override { return 0; }
        time_t duration() const override { return 0; }
    };
    struct Server : httplib::Server {
        std::string answer(std::string request) {
            Pipe pipe;
            pipe.in = std::move(request);
            bool closed = false;
            process_request(pipe, "127.0.0.1", 0, "127.0.0.1", 0, true, closed, {});
            return std::move(pipe.out);
        }
    };
    App app;
    Server server;
};
LocalServer::LocalServer(Vault& vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt)
    : impl_(new Impl{App(std::shared_ptr<Vault>(&vault, [](Vault*) {}), std::move(model), pool, opt), {}}) {
    impl_->server.set_payload_max_length(64 * 1024);
    impl_->app.routes(impl_->server);
    impl_->app.setPort(opt.port);
}
LocalServer::~LocalServer() = default;
std::string LocalServer::answer(std::string request) { return impl_->server.answer(std::move(request)); }

void serve(Vault& vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt) {
    run(std::shared_ptr<Vault>(&vault, [](Vault*) {}), std::move(model), pool, opt);
}
void servePersonal(std::shared_ptr<Vault> vault, std::shared_ptr<const Embedder> model, ThreadPool& pool, const ServerOptions& opt) {
    (void)model->answers();  // now, rather than during the first search
    if (opt.personalRoot.empty() || opt.personalVault.empty()) throw Error("a personal library needs a folder");
    run(std::move(vault), std::move(model), pool, opt);
}

}  // namespace vs
