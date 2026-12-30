// Users, roles and the single access decision that every read path depends on.
#pragma once
#include <compare>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "crypto.hpp"

namespace vs {

enum class Level : uint8_t { Public = 0, Internal = 1, Confidential = 2, Secret = 3 };
const char* levelName(Level l);
Level parseLevel(std::string_view s);  // throws on unknown names

// Who may read a document. Deny by default: no listed role means no access.
struct Acl {
    Level level = Level::Secret;
    std::vector<std::string> roles;      // any one of these; "*" = every signed-in user
    std::vector<std::string> denyRoles;  // overrides everything else
    void normalize();
    auto operator<=>(const Acl&) const = default;
};

// Proof that an identity was established. Only Policy can create one, so code that needs an
// AccessContext cannot be reached with a made-up user name.
class AccessContext {
public:
    const std::string& user() const { return user_; }
    Level clearance() const { return clearance_; }
    const std::set<std::string>& roles() const { return roles_; }  // inherited roles included
    uint64_t credentialEpoch() const { return epoch_; }
    bool isAuditor() const { return roles_.contains("auditor"); }

    // clearance >= level  AND  no denied role  AND  at least one allowed role
    bool canRead(const Acl& acl) const;

private:
    friend class Policy;
    friend struct PersonalLibrary; // session-only PUBLIC reader, no persistent account
    AccessContext() = default;
    std::string user_;
    Level clearance_ = Level::Public;
    std::set<std::string> roles_;
    uint64_t epoch_ = 0;
};

class Policy {
public:
    explicit Policy(KdfParams kdf = {});

    void addRole(const std::string& name, std::vector<std::string> inherits = {});
    bool hasRole(const std::string& name) const { return roles_.contains(name); }

    void addUser(const std::string& name, const std::string& display, std::string_view password, Level clearance,
                 std::vector<std::string> roles);
    void checkNewUser(const std::string& name, const std::vector<std::string>& roles) const;  // throws what addUser would
    bool hasUser(const std::string& name) const { return users_.contains(name); }
    void setPassword(const std::string& name, std::string_view password);
    void setAccess(const std::string& name, std::optional<Level> clearance, std::optional<std::vector<std::string>> roles);
    void setDisabled(const std::string& name, bool disabled);
    void removeUser(const std::string& name);

    // Unknown, disabled and wrong-password all take the same path and time, and look the same.
    std::optional<AccessContext> authenticate(std::string_view name, std::string_view password) const;
    // Re-derives a signed-in user's current rights; empty once disabled, removed or re-credentialed.
    std::optional<AccessContext> resume(const std::string& name, uint64_t credentialEpoch) const;
    // For programs that act for a person, such as an AI assistant: a secret that ends by itself, and with a new
    // password, when the user is disabled, or on request. `expires` is in seconds since 1970. The policy keeps only a hash.
    std::string addToken(const std::string& name, const std::string& label, int64_t expires);
    size_t removeTokens(const std::string& name);  // how many there were
    std::optional<AccessContext> authenticateToken(std::string_view token, int64_t now) const;
    // For the operator, who already holds the vault key.
    AccessContext actAs(const std::string& name) const;

    void validate(const Acl& acl) const;  // throws on unknown or missing roles

    std::string describe() const;  // for `policy show`; contains no credentials
    std::vector<std::string> userNames() const;  // those who may sign in
    Bytes serialize() const;
    static Policy deserialize(std::span<const uint8_t> data);

    static bool isValidName(std::string_view s);
    static constexpr size_t kMaxTokens = 20;    // per user
    static constexpr size_t kMinPassword = 15;  // NIST SP 800-63B-4, single-factor

private:
    struct User {
        std::string display;
        Level clearance = Level::Public;
        std::vector<std::string> roles;
        bool disabled = false;
        uint64_t epoch = 0;
        Salt salt{};
        Digest hash{};
        struct Token {
            std::string label;
            int64_t expires = 0;
            Digest hash{};
        };
        std::vector<Token> tokens;
    };
    AccessContext contextFor(const std::string& name, const User& u) const;
    User& find(const std::string& name);
    [[noreturn]] void unknownRole(const std::string& name) const;
    void checkRoles(const std::vector<std::string>& roles) const;
    void setHash(User& u, std::string_view password);

    KdfParams kdf_;
    Salt dummySalt_{};
    uint64_t nextEpoch_ = 1;
    std::map<std::string, std::vector<std::string>> roles_;  // role -> inherited roles
    std::map<std::string, User, std::less<>> users_;
};

}  // namespace vs
