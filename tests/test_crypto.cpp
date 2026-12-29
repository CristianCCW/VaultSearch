#include <fstream>

#include "helpers.hpp"

TEST_SUITE_BEGIN("crypto");

TEST_CASE("BLAKE2b known answer") {
    // BLAKE2b-256("abc")
    CHECK(toHex(blake2b(std::string_view("abc"))) == "bddd813c634239723171ef3fee98579b94964e3bb1cb3e427262c8c068d52319");
}

TEST_CASE("sealed data opens only with the same key, context and bytes") {
    auto key = SecretKey::random();
    Bytes msg = {1, 2, 3, 4, 5};
    Bytes s = seal(key, "ctx", msg);
    CHECK(unseal(key, "ctx", s) == msg);
    CHECK_THROWS_AS(unseal(key, "other", s), Error);
    CHECK_THROWS_AS(unseal(SecretKey::random(), "ctx", s), Error);
    for (size_t i = 0; i < s.size(); ++i) {
        Bytes t = s;
        t[i] ^= 0x10;
        CHECK_THROWS_AS(unseal(key, "ctx", t), Error);
    }
    for (size_t n = 0; n < s.size(); ++n) CHECK_THROWS_AS(unseal(key, "ctx", std::span(s).first(n)), Error);
    CHECK(seal(key, "ctx", msg) != seal(key, "ctx", msg));
}

TEST_CASE("Argon2id depends on password and salt") {
    Salt a{}, b{};
    b[0] = 1;
    auto hex = [](const SecretKey& k) { return toHex(std::span(k.data(), 32)); };
    CHECK(hex(argon2id("p", a, kFastKdf)) == hex(argon2id("p", a, kFastKdf)));
    CHECK(hex(argon2id("p", a, kFastKdf)) != hex(argon2id("q", a, kFastKdf)));
    CHECK(hex(argon2id("p", a, kFastKdf)) != hex(argon2id("p", b, kFastKdf)));
    CHECK_THROWS_AS(argon2id("p", a, KdfParams{0xFFFFFFFF, 1}), Error);
}

static void makeVault(const fs::path& dir) {
    Vault::create(dir, kPass, model()->digest(), model()->dim(), kFastKdf);
    Vault v(dir, kPass);
    v.updatePolicy(addDemoPolicy);
    ThreadPool pool(2);
    v.updateIndex(pool, [&](const Index& old) { return Index::build(corpus(), old.dim(), old.modelDigest(), pool); });
}

TEST_CASE("vault round trip, wrong passphrase and passphrase change") {
    TempDir t;
    fs::path dir = t.path / "v";
    CHECK_THROWS_AS(Vault::create(dir, "short", model()->digest(), model()->dim(), kFastKdf), Error);
    makeVault(dir);
    ThreadPool pool(1);
    CHECK(Vault(dir, kPass).loadIndex(pool)->docCount() == corpus().size());
    CHECK_THROWS_AS(Vault(dir, "correct horse battery stapl"), Error);
    CHECK_THROWS_AS(Vault::create(dir, kPass, model()->digest(), model()->dim(), kFastKdf), Error);  // never overwrites
    Vault(dir, kPass).changePassphrase("another long passphrase");
    CHECK_THROWS_AS(Vault(dir, kPass), Error);
    CHECK(Vault(dir, "another long passphrase").loadIndex(pool)->docCount() == corpus().size());
}

TEST_CASE("nothing readable is stored on disk") {
    TempDir t;
    makeVault(t.path / "v");
    for (auto& e : fs::directory_iterator(t.path / "v")) {
        std::string raw = readTextFile(e.path());
        for (const char* secret : {"Nightjar", "Larkspur", "nightjar", "maya.chen", "NIST", "vault.create"})
            CHECK_MESSAGE(raw.find(secret) == std::string::npos, e.path().filename().string());
#ifndef _WIN32
        CHECK((fs::status(t.path / "v").permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
        CHECK((fs::status(e.path()).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
#endif
    }
}

TEST_CASE("modified or swapped vault files are rejected") {
    TempDir t;
    fs::path dir = t.path / "v";
    makeVault(dir);
    ThreadPool pool(1);
    for (const char* name : {"policy.vault", "index.vault"}) {
        Bytes good = readFile(dir / name);
        for (size_t at : {size_t{0}, size_t{30}, good.size() / 2, good.size() - 1}) {
            Bytes bad = good;
            bad[at] ^= 1;
            writeFileAtomic(dir / name, bad);
            Vault v(dir, kPass);
            CHECK_THROWS_AS((void)(std::string(name) == "policy.vault" ? (v.loadPolicy(), 0) : (v.loadIndex(pool), 0)), Error);
        }
        writeFileAtomic(dir / name, good);
    }
    Bytes p = readFile(dir / "policy.vault");
    writeFileAtomic(dir / "index.vault", p);
    CHECK_THROWS_AS(Vault(dir, kPass).loadIndex(pool), Error);
    // A policy from a different vault does not carry over either.
    makeVault(t.path / "w");
    writeFileAtomic(dir / "policy.vault", readFile(t.path / "w/policy.vault"));
    CHECK_THROWS_AS(Vault(dir, kPass).loadPolicy(), Error);
    // Weakened key-derivation settings in the header are detected.
    std::string h = readTextFile(dir / "vault.json");
    size_t k = h.find("\"passes\": 1");
    REQUIRE(k != std::string::npos);
    h.replace(k, 11, "\"passes\": 2");
    writeFileAtomic(dir / "vault.json", std::span(reinterpret_cast<const uint8_t*>(h.data()), h.size()));
    CHECK_THROWS_AS(Vault(dir, kPass), Error);
}

TEST_CASE("parsers survive corrupted plaintext") {
    ThreadPool pool(1);
    std::vector<EmbeddedDocument> few(corpus().begin(), corpus().begin() + 3);
    Bytes index = Index::build(few, model()->dim(), model()->digest(), pool)->serialize(), policy = demoPolicy().serialize();
    std::mt19937 rng(3);
    for (int i = 0; i < 1500; ++i) {
        for (const Bytes* src : {&index, &policy}) {
            Bytes b = *src;
            for (int k = 0; k < 4; ++k) b[rng() % std::min<size_t>(b.size(), 400)] = static_cast<uint8_t>(rng());
            if (rng() % 3 == 0) b.resize(rng() % b.size());
            try {
                if (src == &index) (void)Index::deserialize(b, pool);
                else (void)Policy::deserialize(b);
            } catch (const Error&) {
            }
        }
    }
    CHECK(true);  // reaching here without a crash or sanitizer report is the point
}
TEST_SUITE_END();
