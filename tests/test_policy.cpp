#include <chrono>

#include "helpers.hpp"

TEST_SUITE_BEGIN("policy");

TEST_CASE("access needs clearance, a role and no denial") {
    Policy p = demoPolicy();
    auto sam = p.actAs("sam.okafor"), maya = p.actAs("maya.chen"), lena = p.actAs("lena.fischer");
    CHECK(maya.canRead({Level::Secret, {"security"}, {}}));  // inherited role
    CHECK(maya.canRead({Level::Internal, {"employee"}, {}}));
    CHECK_FALSE(maya.canRead({Level::Secret, {"executive"}, {}}));    // clearance alone is not enough
    CHECK_FALSE(lena.canRead({Level::Secret, {"engineering"}, {}}));  // role alone is not enough
    CHECK_FALSE(maya.canRead({Level::Public, {}, {}}));               // no roles listed: nobody
    CHECK(sam.canRead({Level::Public, {"*"}, {}}));
    CHECK_FALSE(sam.canRead({Level::Internal, {"*"}, {"contractor"}}));  // denial wins
    CHECK_FALSE(maya.canRead({Level::Public, {"*"}, {"*"}}));
}

TEST_CASE("decision agrees with an independent model on random rules") {
    std::mt19937 rng(11);
    for (int round = 0; round < 300; ++round) {
        Policy p(KdfParams{8, 1});
        std::vector<std::string> names;
        std::vector<std::vector<size_t>> parents;
        for (size_t i = 0; i < 7; ++i) {
            std::vector<std::string> inh;
            parents.emplace_back();
            for (size_t j = 0; j < i; ++j)
                if (rng() % 4 == 0) {
                    inh.push_back(names[j]);
                    parents[i].push_back(j);
                }
            names.push_back("r" + std::to_string(i));
            p.addRole(names[i], inh);
        }
        bool has[7] = {};
        std::vector<std::string> mine;
        for (size_t i = 0; i < 7; ++i)
            if (rng() % 4 == 0) {
                has[i] = true;
                mine.push_back(names[i]);
            }
        for (size_t i = 7; i-- > 0;)
            if (has[i])
                for (size_t j : parents[i]) has[j] = true;
        auto level = static_cast<Level>(rng() % 4);
        p.addUser("u", "", "a long enough password", level, mine);
        AccessContext u = p.actAs("u");
        for (int k = 0; k < 40; ++k) {
            Acl a;
            a.level = static_cast<Level>(rng() % 4);
            bool allowed = false, denied = false;
            for (size_t i = 0; i < 7; ++i) {
                if (rng() % 4 == 0) {
                    a.roles.push_back(names[i]);
                    allowed |= has[i];
                }
                if (rng() % 10 == 0) {
                    a.denyRoles.push_back(names[i]);
                    denied |= has[i];
                }
            }
            if (rng() % 8 == 0) {
                a.roles.push_back("*");
                allowed = true;
            }
            REQUIRE(u.canRead(a) == (allowed && !denied && static_cast<int>(level) >= static_cast<int>(a.level)));
        }
    }
}

TEST_CASE("authentication") {
    Policy p = demoPolicy();
    CHECK(p.authenticate("maya.chen", kDemoPassword)->user() == "maya.chen");
    CHECK_FALSE(p.authenticate("maya.chen", "demo-password-onlY"));
    CHECK_FALSE(p.authenticate("maya.chen", ""));
    CHECK_FALSE(p.authenticate("nobody", kDemoPassword));
    CHECK_FALSE(p.authenticate("nobody", ""));
    p.setDisabled("maya.chen", true);
    CHECK_FALSE(p.authenticate("maya.chen", kDemoPassword));
    CHECK_THROWS_AS(p.actAs("maya.chen"), Error);
}

TEST_CASE("sessions end when credentials change, and rights are always current") {
    Policy p = demoPolicy();
    auto s = *p.authenticate("maya.chen", kDemoPassword);
    p.setAccess("maya.chen", Level::Public, std::vector<std::string>{"contractor"});
    auto now = p.resume("maya.chen", s.credentialEpoch());
    REQUIRE(now);
    CHECK_FALSE(now->canRead({Level::Secret, {"security"}, {}}));
    p.setPassword("maya.chen", "a brand new password");
    CHECK_FALSE(p.resume("maya.chen", s.credentialEpoch()));
    // A re-created account must not inherit the old one's sessions.
    auto t = *p.authenticate("omar.haddad", kDemoPassword);
    p.removeUser("omar.haddad");
    p.addUser("omar.haddad", "", "a long enough password", Level::Public, {});
    CHECK_FALSE(p.resume("omar.haddad", t.credentialEpoch()));
}

TEST_CASE("bad administrative input is refused") {
    Policy p = demoPolicy();
    CHECK_THROWS_AS(p.addUser("maya.chen", "", "a long enough password", Level::Public, {}), Error);
    CHECK_THROWS_AS(p.addUser("Bad Name", "", "a long enough password", Level::Public, {}), Error);
    CHECK_THROWS_AS(p.addUser("x", "", "too short", Level::Public, {}), Error);
    CHECK_THROWS_AS(p.addUser("x", "", "a long enough password", Level::Public, {"nosuchrole"}), Error);
    CHECK_THROWS_WITH(p.checkNewUser("x", {"nosuchrole"}), doctest::Contains("this vault has: auditor, "));
    CHECK_THROWS_AS(p.checkNewUser("maya.chen", {}), Error);
    CHECK_NOTHROW(p.checkNewUser("x", {"employee"}));
    CHECK_THROWS_AS(p.addRole("x", {"nosuchrole"}), Error);
    CHECK_THROWS_AS(p.addRole("*"), Error);
    CHECK_THROWS_AS(p.validate({Level::Public, {}, {}}), Error);
    CHECK_THROWS_AS(p.validate({Level::Public, {"typo"}, {}}), Error);
    CHECK_THROWS_AS(p.validate({Level::Public, {"*"}, {"typo"}}), Error);
    CHECK_THROWS_AS(parseLevel("TOPSECRET"), Error);
    CHECK_THROWS_AS(parseLevel(""), Error);
    CHECK(parseLevel("secret") == Level::Secret);
}

TEST_CASE("policy survives storage") {
    Policy p = Policy::deserialize(demoPolicy().serialize());
    CHECK(p.describe() == demoPolicy().describe());
    CHECK(p.authenticate("maya.chen", kDemoPassword));
    CHECK(p.describe().find(kDemoPassword) == std::string::npos);
}
TEST_CASE("an unknown name costs as much time as a wrong password") {
    Policy p(KdfParams{16 * 1024, 1});
    p.addUser("jane", "Jane", "a long password for jane", Level::Public, {});
    const auto time = [&](const char* name) {
        auto best = std::chrono::steady_clock::duration::max();
        for (int i = 0; i < 5; ++i) {
            const auto start = std::chrono::steady_clock::now();
            CHECK_FALSE(p.authenticate(name, "a wrong password"));
            best = std::min(best, std::chrono::steady_clock::now() - start);
        }
        return best;
    };
    CHECK(time("nobody") * 3 > time("jane"));
}

TEST_CASE("tokens stand for a person until they end") {
    Policy p = demoPolicy();
    const Bytes before = p.serialize();
    const std::string a = p.addToken("maya.chen", "laptop", 1000), b = p.addToken("sam.okafor", "", 2000);
    CHECK(a != b);
    CHECK(p.authenticateToken(a, 999)->user() == "maya.chen");
    CHECK(p.authenticateToken(a, 999)->clearance() == p.actAs("maya.chen").clearance());
    CHECK_FALSE(p.authenticateToken(a, 1000));
    CHECK_FALSE(p.authenticateToken("", 0));
    CHECK_FALSE(p.authenticateToken(a + "0", 0));
    CHECK_THROWS_AS(p.addToken("nobody", "", 1000), Error);
    const Bytes stored = p.serialize();
    CHECK(std::search(stored.begin(), stored.end(), a.begin() + 4, a.end()) == stored.end());  // only a hash is kept
    Policy again = Policy::deserialize(stored);
    CHECK(again.authenticateToken(a, 0)->user() == "maya.chen");
    CHECK(again.authenticateToken(b, 0)->user() == "sam.okafor");
    CHECK(again.serialize() == stored);
    for (size_t n = 1; n < stored.size(); n += 7) CHECK_THROWS_AS(Policy::deserialize(std::span(stored).first(n)), Error);
    again.setDisabled("maya.chen", true);
    again.setDisabled("maya.chen", false);
    CHECK_FALSE(again.authenticateToken(a, 0));
    CHECK(again.removeTokens("sam.okafor") == 1);
    CHECK_FALSE(again.authenticateToken(b, 0));
    CHECK(p.removeTokens("maya.chen") == 1);
    p.removeTokens("sam.okafor");
    CHECK(p.serialize() == before);  // without tokens, older programs can read the vault again
    for (size_t i = 0; i < Policy::kMaxTokens; ++i) p.addToken("maya.chen", "", 1000);
    CHECK_THROWS_AS(p.addToken("maya.chen", "", 1000), Error);
}

TEST_SUITE_END();
