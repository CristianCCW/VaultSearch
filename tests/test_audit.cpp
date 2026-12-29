#include <fstream>

#include "helpers.hpp"

TEST_SUITE_BEGIN("audit");

static std::vector<Bytes> frames(const fs::path& p) {
    Bytes b = readFile(p);
    std::vector<Bytes> out;
    for (size_t i = 0; i < b.size();) {
        uint32_t n;
        std::memcpy(&n, &b[i], 4);
        out.emplace_back(b.begin() + static_cast<ptrdiff_t>(i), b.begin() + static_cast<ptrdiff_t>(i + 4 + n));
        i += 4 + n;
    }
    return out;
}
static void store(const fs::path& p, const std::vector<Bytes>& f) {
    Bytes b;
    for (auto& x : f) b.insert(b.end(), x.begin(), x.end());
    writeFileAtomic(p, b);
}

TEST_CASE("records are chained, encrypted and shared between processes") {
    TempDir t;
    auto key = SecretKey::random();
    AuditLog a(t.path, key), b(t.path, key);
    a.initialize();
    CHECK_THROWS_AS(b.initialize(), Error);
    a.append("ann", "search", R"({"query":"nightjar"})");
    b.append("bob", "login");
    a.append("ann", "logout");
    std::vector<std::string> seen;
    auto s = b.verify([&](const std::string& r) { seen.push_back(nlohmann::json::parse(r)["actor"]); });
    CHECK(s.records == 3);
    CHECK(seen == std::vector<std::string>{"ann", "bob", "ann"});
    CHECK(readTextFile(t.path / "audit.log").find("nightjar") == std::string::npos);
}

TEST_CASE("every kind of tampering is detected, and stops further use") {
    TempDir t;
    auto key = SecretKey::random();
    AuditLog log(t.path, key);
    log.initialize();
    for (int i = 0; i < 6; ++i) log.append("u" + std::to_string(i), "x");
    const fs::path file = t.path / "audit.log", head = t.path / "audit.head";
    const auto good = frames(file);
    REQUIRE(good.size() == 6);
    auto expectBroken = [&](const char* what) {
        CAPTURE(what);
        CHECK_THROWS_AS(AuditLog(t.path, key).verify(), Error);
        CHECK_THROWS_AS(AuditLog(t.path, key).append("x", "y"), Error);
        store(file, good);
        CHECK(AuditLog(t.path, key).verify().records == 6);
    };
    auto f = good;
    f[2][50] ^= 1;
    store(file, f);
    expectBroken("edited");
    f = good;
    std::swap(f[1], f[2]);
    store(file, f);
    expectBroken("reordered");
    f = good;
    f.erase(f.begin() + 3);
    store(file, f);
    expectBroken("deleted from the middle");
    f = good;
    f.pop_back();
    store(file, f);
    expectBroken("cut at the end");
    f = good;
    f.insert(f.begin() + 1, good[0]);
    store(file, f);
    expectBroken("duplicated");
    f = good;
    f.back().resize(20);
    store(file, f);
    expectBroken("last acknowledged record torn");
    store(file, {});
    expectBroken("emptied");
    fs::remove(head);
    CHECK_THROWS_AS(AuditLog(t.path, key).verify(), Error);
    fs::remove(file);  // removing everything does not look like a fresh start
    CHECK_THROWS_AS(AuditLog(t.path, key).append("x", "y"), Error);
}

TEST_CASE("a write interrupted by a crash is cleaned up") {
    TempDir t;
    auto key = SecretKey::random();
    AuditLog(t.path, key).initialize();
    AuditLog(t.path, key).append("a", "x");
    appendFileDurable(t.path / "audit.log", Bytes{200, 0, 0, 0, 1, 2, 3});  // torn, never acknowledged
    AuditLog(t.path, key).append("b", "y");
    CHECK(AuditLog(t.path, key).verify().records == 2);
    // Crash after the record but before the counter: the record is kept.
    Bytes head = readFile(t.path / "audit.head");
    AuditLog(t.path, key).append("c", "z");
    writeFileAtomic(t.path / "audit.head", head);
    CHECK(AuditLog(t.path, key).verify().records == 3);
    AuditLog(t.path, key).append("d", "z");
    CHECK(AuditLog(t.path, key).verify().records == 4);
}

TEST_CASE("a vault still opens after a crash at any point of writing to the log") {
    TempDir t;
    const fs::path dir = t.path / "v", log = dir / "audit.log", head = dir / "audit.head";
    Vault::create(dir, kPass, Digest{}, 4, kFastKdf);
    const auto use = [&] {  // reads first, then writes, as every command does
        Vault v(dir, kPass);
        v.updatePolicy([](Policy& p) { p.addRole("r" + std::to_string(p.serialize().size())); });
        v.audit().append("a", "b");
    };
    // The record is written, the counter is not.
    const Bytes before = readFile(head);
    Vault(dir, kPass).audit().append("a", "b");
    writeFileAtomic(head, before);
    use();
    for (const Bytes& torn : {Bytes{200}, Bytes{200, 0, 0, 0, 1, 2, 3}, Bytes(500)}) {
        appendFileDurable(log, torn);
        const uint64_t kept = fs::file_size(log) - torn.size();
        CHECK_NOTHROW(Vault(dir, kPass).audit().verify());
        CHECK(fs::file_size(log) == kept);
        appendFileDurable(log, torn);
        CHECK_NOTHROW(use());
    }
}

TEST_CASE("a record whose end never reached the disk is dropped, unless it was counted") {
    TempDir t, state;
    const fs::path dir = t.path / "v", log = dir / "audit.log", head = dir / "audit.head";
    Vault::create(dir, kPass, Digest{}, 4, kFastKdf, state.path);
    const Bytes count = readFile(head);
    const auto kept = fs::file_size(log);
    Vault(dir, kPass, state.path).audit().append("a", "b");
    Bytes all = readFile(log);
    std::fill(all.end() - 20, all.end(), uint8_t{0});
    writeFileAtomic(log, all);
    CHECK_THROWS_AS(Vault(dir, kPass, state.path).audit().verify(), Error);
    writeFileAtomic(head, count);
    fs::remove_all(state.path);
    CHECK_NOTHROW(Vault(dir, kPass, state.path).audit().verify());
    CHECK(fs::file_size(log) == kept);
}

TEST_CASE("a former passphrase cannot be brought back") {
    TempDir t;
    const fs::path dir = t.path / "v";
    Vault::create(dir, kPass, Digest{}, 4, kFastKdf);
    const Bytes old = readFile(dir / "vault.json");
    Vault(dir, kPass).changePassphrase("another long passphrase");
    const Bytes now = readFile(dir / "vault.json");
    CHECK_NOTHROW(Vault(dir, "another long passphrase").loadPolicy());
    writeFileAtomic(dir / "vault.json", old);
    CHECK_THROWS_AS(Vault(dir, kPass).loadPolicy(), Error);
    CHECK_THROWS_AS(Vault(dir, kPass).checkHeader(), Error);
    writeFileAtomic(dir / "vault.json", now);
    CHECK_NOTHROW(Vault(dir, "another long passphrase").loadPolicy());
}

TEST_CASE("an older copy of a vault file is refused") {
    TempDir t;
    fs::path dir = t.path / "v";
    Vault::create(dir, kPass, Digest{}, 4, kFastKdf);
    Vault v(dir, kPass);
    v.updatePolicy(addDemoPolicy);
    ThreadPool pool(1);
    Bytes oldPolicy = readFile(dir / "policy.vault"), oldIndex = readFile(dir / "index.vault");
    v.updatePolicy([](Policy& p) { p.setDisabled("maya.chen", true); });  // someone is fired...
    Bytes newPolicy = readFile(dir / "policy.vault");
    writeFileAtomic(dir / "policy.vault", oldPolicy);  // ...and puts the old rights back
    CHECK_THROWS_AS(v.loadPolicy(), Error);
    CHECK_THROWS_AS(Vault(dir, kPass).loadPolicy(), Error);
    CHECK_THROWS_AS(v.updatePolicy([](Policy&) {}), Error);
    writeFileAtomic(dir / "policy.vault", newPolicy);
    CHECK_THROWS_AS(v.loadPolicy().actAs("maya.chen"), Error);
    v.updateIndex(pool, [&](const Index& o) { return Index::build({}, o.dim(), o.modelDigest(), pool); });
    writeFileAtomic(dir / "index.vault", oldIndex);
    CHECK_THROWS_AS(v.loadIndex(pool), Error);
}

TEST_CASE("an older copy of the whole vault is refused until it is accepted") {
    TempDir t, state;
    fs::path dir = t.path / "v", backup = t.path / "backup";
    Vault::create(dir, kPass, Digest{}, 4, kFastKdf, state.path);
    Vault v(dir, kPass, state.path);
    v.updatePolicy(addDemoPolicy);
    fs::copy(dir, backup);
    v.updatePolicy([](Policy& p) { p.setDisabled("maya.chen", true); });
    CHECK_THROWS_AS(v.loadPolicy().actAs("maya.chen"), Error);

    fs::rename(dir, t.path / "newer");
    fs::rename(backup, dir);
    CHECK_THROWS_AS(v.loadPolicy(), Error);  // a running server notices too
    Vault old(dir, kPass, state.path);
    CHECK_THROWS_AS(old.loadPolicy(), Error);
    CHECK_THROWS_AS(old.audit().verify(), Error);
    CHECK_THROWS_AS(old.audit().append("operator", "x"), Error);
    CHECK_THROWS_AS(old.updatePolicy([](Policy&) {}), Error);

    // The newer vault still works, also from another place.
    CHECK_NOTHROW(Vault(t.path / "newer", kPass, state.path).loadPolicy());

    old.audit().acceptRestore();
    CHECK_NOTHROW(old.loadPolicy().actAs("maya.chen"));
    std::string last;
    Vault(dir, kPass, state.path).audit().verify([&](const std::string& r) { last = r; });
    CHECK(nlohmann::json::parse(last)["action"] == "vault.restore.accepted");

    // Now the two histories have parted, and the abandoned one is refused.
    for (int i = 0; i < 9; ++i) old.audit().append("operator", "x");
    CHECK_THROWS_AS(Vault(t.path / "newer", kPass, state.path).loadPolicy(), Error);

    // A computer without a witness can only start trusting what it sees.
    TempDir other;
    Vault elsewhere(dir, kPass, other.path);
    CHECK_FALSE(elsewhere.audit().hasWitness());
    CHECK_NOTHROW(elsewhere.loadPolicy());
    CHECK(elsewhere.audit().hasWitness());
}

TEST_CASE("a save interrupted at any point leaves a usable vault") {
    TempDir t;
    fs::path dir = t.path / "v";
    Vault::create(dir, kPass, Digest{}, 4, kFastKdf);
    Vault v(dir, kPass);
    // Stopped after announcing the save, before replacing the file.
    v.audit().beginSave("policy.vault", std::string(48, 'a'));
    CHECK_NOTHROW(v.loadPolicy());
    v.updatePolicy([](Policy& p) { p.addRole("one"); });
    CHECK(v.loadPolicy().hasRole("one"));
    // Stopped after replacing the file, before confirming. Repeated, to catch lost bookkeeping.
    Bytes before = readFile(dir / "policy.vault");
    v.updatePolicy([](Policy& p) { p.addRole("two"); });
    Bytes after = readFile(dir / "policy.vault");
    auto state = v.audit().fileVersion("policy.vault");
    v.audit().finishSave("policy.vault", toHex(std::span(before).first(24)));  // pretend history: old committed...
    v.audit().beginSave("policy.vault", state.committed);                      // ...new announced only
    CHECK(v.loadPolicy().hasRole("two"));
    v.updatePolicy([](Policy& p) { p.addRole("three"); });
    CHECK(v.loadPolicy().hasRole("three"));
    writeFileAtomic(dir / "policy.vault", after);
    CHECK_THROWS_AS(v.loadPolicy(), Error);
}

TEST_CASE("terminal output carries no control sequences") {
    CHECK(forTerminal("a\x1b[31mb\r\x07\nc\t\xC2\x9B" "d é") == "a[31mb\nc\td é");
}

TEST_CASE("concurrent writers keep the chain intact") {
    TempDir t;
    auto key = SecretKey::random();
    AuditLog shared(t.path, key);
    shared.initialize();
    std::vector<std::thread> th;
    for (int i = 0; i < 4; ++i)
        th.emplace_back([&, i] {
            AuditLog own(t.path, key);  // like a separate process
            for (int k = 0; k < 15; ++k) (i % 2 ? own : shared).append("t" + std::to_string(i), "x");
        });
    for (auto& x : th) x.join();
    CHECK(shared.verify().records == 60);
}
TEST_SUITE_END();
