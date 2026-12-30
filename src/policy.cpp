#include "policy.hpp"

#include <algorithm>

#include "serialize.hpp"
#include "text.hpp"

namespace vs {
namespace {

const std::string kTokenStart = "vst_";
constexpr const char* kLevels[] = {"PUBLIC", "INTERNAL", "CONFIDENTIAL", "SECRET"};

Digest hashPassword(std::string_view password, const Salt& salt, const KdfParams& kdf) {
    SecretKey k = argon2id(password, salt, kdf);
    Digest d;
    std::copy_n(k.data(), d.size(), d.begin());
    return d;
}

void writeList(ByteWriter& w, const std::vector<std::string>& v) {
    w.put(static_cast<uint32_t>(v.size()));
    for (auto& s : v) w.str(s);
}
std::vector<std::string> readList(ByteReader& r) {
    std::vector<std::string> v(r.count());
    for (auto& s : v) s = r.str();
    return v;
}
template <size_t N>
void readInto(ByteReader& r, std::array<uint8_t, N>& a) {
    std::copy_n(r.need(N), N, a.begin());
}
template <size_t N>
void writeRaw(ByteWriter& w, const std::array<uint8_t, N>& a) {
    for (uint8_t b : a) w.put(b);
}

void sortUnique(std::vector<std::string>& v) {
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}

}  // namespace

const char* levelName(Level l) { return kLevels[static_cast<size_t>(l)]; }

Level parseLevel(std::string_view s) {
    for (uint8_t i = 0; i < 4; ++i) {
        std::string_view n = kLevels[i];
        if (s.size() == n.size() &&
            std::equal(s.begin(), s.end(), n.begin(), [](char a, char b) { return a == b || a == b + 32; }))
            return static_cast<Level>(i);
    }
    throw Error("unknown classification \"" + std::string(s) + "\" (use PUBLIC, INTERNAL, CONFIDENTIAL or SECRET)");
}

void Acl::normalize() {
    sortUnique(roles);
    sortUnique(denyRoles);
}

bool AccessContext::canRead(const Acl& acl) const {
    if (clearance_ < acl.level) return false;
    for (auto& r : acl.denyRoles)
        if (r == "*" || roles_.contains(r)) return false;
    for (auto& r : acl.roles)
        if (r == "*" || roles_.contains(r)) return true;
    return false;
}

Policy::Policy(KdfParams kdf) : kdf_(kdf) {
    kdf_.check();
    randomBytes(dummySalt_);
    addRole("auditor");
}

bool Policy::isValidName(std::string_view s) {
    return !s.empty() && s.size() <= 64 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    });
}

void Policy::addRole(const std::string& name, std::vector<std::string> inherits) {
    if (!isValidName(name)) throw Error("invalid role name \"" + name + "\" (lowercase letters, digits, . _ -)");
    if (roles_.contains(name)) throw Error("role already exists: " + name);
    checkRoles(inherits);  // parents must exist first, so cycles cannot form
    sortUnique(inherits);
    roles_[name] = std::move(inherits);
}

void Policy::unknownRole(const std::string& name) const {
    std::string known;
    for (auto& [role, _] : roles_) known += (known.empty() ? "" : ", ") + role;
    throw Error("unknown role: " + name + " (this vault has: " + known + ")");
}

void Policy::checkRoles(const std::vector<std::string>& roles) const {
    for (auto& r : roles)
        if (!roles_.contains(r)) unknownRole(r);
}

void Policy::checkNewUser(const std::string& name, const std::vector<std::string>& roles) const {
    if (!isValidName(name)) throw Error("invalid user name \"" + name + "\" (lowercase letters, digits, . _ -)");
    if (users_.contains(name)) throw Error("user already exists: " + name);
    checkRoles(roles);
}

void Policy::setHash(User& u, std::string_view password) {
    if (!uni::isValidUtf8(password)) throw Error("password is not valid UTF-8");
    size_t chars = 0;
    for (size_t i = 0; i < password.size(); ++chars) uni::next(password, i);
    if (chars < kMinPassword) throw Error("password must have at least " + std::to_string(kMinPassword) + " characters");
    if (password.size() > 1024) throw Error("password is too long");
    randomBytes(u.salt);
    u.hash = hashPassword(password, u.salt, kdf_);
    u.epoch = nextEpoch_++;
}

void Policy::addUser(const std::string& name, const std::string& display, std::string_view password, Level clearance,
                     std::vector<std::string> roles) {
    checkNewUser(name, roles);
    sortUnique(roles);
    User u;
    u.display = display;
    u.clearance = clearance;
    u.roles = std::move(roles);
    setHash(u, password);
    users_.emplace(name, std::move(u));
}

Policy::User& Policy::find(const std::string& name) {
    auto it = users_.find(name);
    if (it == users_.end()) throw Error("no such user: " + name);
    return it->second;
}

void Policy::setPassword(const std::string& name, std::string_view password) {
    User& u = find(name);
    setHash(u, password);
    u.tokens.clear();
}

std::string Policy::addToken(const std::string& name, const std::string& label, int64_t expires) {
    User& u = find(name);
    if (u.disabled) throw Error("user is disabled: " + name);
    if (label.size() > 100) throw Error("the label is too long");
    if (u.tokens.size() >= kMaxTokens) throw Error("too many tokens for " + name + "; end them first with: user revoke " + name);
    std::array<uint8_t, 32> secret;
    randomBytes(secret);
    std::string token = kTokenStart + toHex(secret);
    wipe(secret.data(), secret.size());
    u.tokens.push_back({label, expires, blake2b(token)});  // 256 random bits need no slow hash
    return token;
}

size_t Policy::removeTokens(const std::string& name) {
    User& u = find(name);
    const size_t n = u.tokens.size();
    u.tokens.clear();
    return n;
}

std::optional<AccessContext> Policy::authenticateToken(std::string_view token, int64_t now) const {
    if (token.size() != kTokenStart.size() + 64 || !token.starts_with(kTokenStart)) return std::nullopt;
    const Digest hash = blake2b(token);
    for (auto& [name, u] : users_)
        for (auto& t : u.tokens)
            if (constantTimeEqual(t.hash, hash)) return u.disabled || t.expires <= now ? std::nullopt : std::optional(contextFor(name, u));
    return std::nullopt;
}

void Policy::setAccess(const std::string& name, std::optional<Level> clearance,
                       std::optional<std::vector<std::string>> roles) {
    User& u = find(name);
    if (roles) {
        checkRoles(*roles);
        sortUnique(*roles);
        u.roles = std::move(*roles);
    }
    if (clearance) u.clearance = *clearance;
}

void Policy::setDisabled(const std::string& name, bool disabled) {
    User& u = find(name);
    u.disabled = disabled;
    u.tokens.clear();
    u.epoch = nextEpoch_++;  // ends existing sessions
}

void Policy::removeUser(const std::string& name) {
    find(name);
    users_.erase(name);
}

AccessContext Policy::contextFor(const std::string& name, const User& u) const {
    AccessContext c;
    c.user_ = name;
    c.clearance_ = u.clearance;
    c.epoch_ = u.epoch;
    std::vector<std::string> todo = u.roles;
    while (!todo.empty()) {
        std::string r = std::move(todo.back());
        todo.pop_back();
        auto it = roles_.find(r);
        if (it != roles_.end() && c.roles_.insert(r).second)
            todo.insert(todo.end(), it->second.begin(), it->second.end());
    }
    return c;
}

std::optional<AccessContext> Policy::authenticate(std::string_view name, std::string_view password) const {
    auto it = users_.find(name);
    const bool known = it != users_.end();
    static constexpr Digest kNone{};
    // The expensive hash runs whether or not the account exists.
    Digest got = hashPassword(password.substr(0, 1024), known ? it->second.salt : dummySalt_, kdf_);
    bool match = constantTimeEqual(got, known ? it->second.hash : kNone);
    wipe(got.data(), got.size());
    if (!match || !known || it->second.disabled || password.size() > 1024) return std::nullopt;
    return contextFor(it->first, it->second);
}

std::optional<AccessContext> Policy::resume(const std::string& name, uint64_t epoch) const {
    auto it = users_.find(name);
    if (it == users_.end() || it->second.disabled || it->second.epoch != epoch) return std::nullopt;
    return contextFor(it->first, it->second);
}

AccessContext Policy::actAs(const std::string& name) const {
    auto it = users_.find(name);
    if (it == users_.end()) throw Error("no such user: " + name);
    if (it->second.disabled) throw Error("user is disabled: " + name);
    return contextFor(it->first, it->second);
}

void Policy::validate(const Acl& acl) const {
    if (acl.roles.empty()) throw Error("a document needs at least one role (use \"*\" for every signed-in user)");
    for (auto* list : {&acl.roles, &acl.denyRoles})
        for (auto& r : *list)
            if (r != "*" && !roles_.contains(r)) unknownRole(r);
}

std::vector<std::string> Policy::userNames() const {
    std::vector<std::string> out;
    for (auto& [name, u] : users_)
        if (!u.disabled) out.push_back(name);
    return out;
}

std::string Policy::describe() const {
    auto join = [](const std::vector<std::string>& v) {
        std::string s;
        for (auto& x : v) s += (s.empty() ? "" : ", ") + x;
        return s.empty() ? std::string("-") : s;
    };
    std::string out = "Roles\n";
    for (auto& [n, inh] : roles_) out += "  " + n + (inh.empty() ? "" : "  (includes " + join(inh) + ")") + "\n";
    out += "Users\n";
    for (auto& [n, u] : users_)
        out += "  " + n + "  " + levelName(u.clearance) + "  roles: " + join(u.roles) + (u.disabled ? "  DISABLED" : "") +
               "  " + u.display + (u.tokens.empty() ? "" : "  tokens: " + std::to_string(u.tokens.size())) + "\n";
    return out;
}

Bytes Policy::serialize() const {
    // Version 1 has no tokens. A vault without any stays readable for older programs.
    const bool tokens = std::any_of(users_.begin(), users_.end(), [](auto& u) { return !u.second.tokens.empty(); });
    ByteWriter w;
    w.put(uint32_t{tokens ? 2u : 1u});
    w.put(kdf_.memoryKiB);
    w.put(kdf_.passes);
    writeRaw(w, dummySalt_);
    w.put(nextEpoch_);
    w.put(static_cast<uint32_t>(roles_.size()));
    for (auto& [n, inh] : roles_) {
        w.str(n);
        writeList(w, inh);
    }
    w.put(static_cast<uint32_t>(users_.size()));
    for (auto& [n, u] : users_) {
        w.str(n);
        w.str(u.display);
        w.put(static_cast<uint8_t>(u.clearance));
        writeList(w, u.roles);
        w.put(static_cast<uint8_t>(u.disabled));
        w.put(u.epoch);
        writeRaw(w, u.salt);
        writeRaw(w, u.hash);
        if (!tokens) continue;
        w.put(static_cast<uint32_t>(u.tokens.size()));
        for (auto& t : u.tokens) {
            w.str(t.label);
            w.put(t.expires);
            writeRaw(w, t.hash);
        }
    }
    return w.take();
}

Policy Policy::deserialize(std::span<const uint8_t> data) {
    ByteReader r(data);
    const uint32_t version = r.get<uint32_t>();
    if (version != 1 && version != 2) throw Error("unsupported policy version");
    KdfParams kdf;
    kdf.memoryKiB = r.get<uint32_t>();
    kdf.passes = r.get<uint32_t>();
    Policy p(kdf);
    readInto(r, p.dummySalt_);
    p.nextEpoch_ = r.get<uint64_t>();
    p.roles_.clear();
    for (uint32_t i = 0, n = r.count(); i < n; ++i) {
        std::string name = r.str();
        p.roles_[name] = readList(r);
    }
    for (uint32_t i = 0, n = r.count(); i < n; ++i) {
        std::string name = r.str();
        User u;
        u.display = r.str();
        uint8_t level = r.get<uint8_t>();
        if (level > 3) throw Error("corrupt policy");
        u.clearance = static_cast<Level>(level);
        u.roles = readList(r);
        u.disabled = r.get<uint8_t>() != 0;
        u.epoch = r.get<uint64_t>();
        readInto(r, u.salt);
        readInto(r, u.hash);
        if (version == 2) {
            u.tokens.resize(r.count());
            for (auto& t : u.tokens) {
                t.label = r.str();
                t.expires = r.get<int64_t>();
                readInto(r, t.hash);
            }
        }
        p.users_.emplace(std::move(name), std::move(u));
    }
    if (r.remaining()) throw Error("corrupt policy");
    return p;
}

}  // namespace vs
