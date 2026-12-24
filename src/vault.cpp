#include "vault.hpp"

#include <fstream>

#include "json.hpp"

namespace fs = std::filesystem;
using nlohmann::ordered_json;

namespace vs {
namespace {

constexpr int kFormat = 1;

std::string headerContext(const KdfParams& kdf, const Salt& salt) {
    return "vaultsearch-header:" + std::to_string(kFormat) + ":" + std::to_string(kdf.memoryKiB) + ":" +
           std::to_string(kdf.passes) + ":" + toHex(salt);
}

void writeHeader(const fs::path& dir, std::string_view passphrase, const SecretKey& master, const KdfParams& kdf) {
    if (passphrase.size() < Policy::kMinPassword)
        throw Error("the vault passphrase must have at least " + std::to_string(Policy::kMinPassword) + " characters");
    Salt salt;
    randomBytes(salt);
    SecretKey kek = argon2id(passphrase, salt, kdf);
    ordered_json j;
    j["format"] = kFormat;
    j["kdf"] = "argon2id";
    j["memory_kib"] = kdf.memoryKiB;
    j["passes"] = kdf.passes;
    j["salt"] = toHex(salt);
    j["wrapped_key"] = toHex(seal(kek, headerContext(kdf, salt), std::span(master.data(), master.size())));
    std::string s = j.dump(2) + "\n";
    writeFileAtomic(dir / "vault.json", std::span(reinterpret_cast<const uint8_t*>(s.data()), s.size()));
}

}  // namespace

void Vault::create(const fs::path& dir, std::string_view passphrase, const Digest& model, size_t dim, const KdfParams& kdf) {
    if (fs::exists(dir) && !fs::is_empty(dir)) throw Error("directory is not empty: " + dir.string());
    if (passphrase.size() < Policy::kMinPassword)
        throw Error("the vault passphrase must have at least " + std::to_string(Policy::kMinPassword) + " characters");
    createPrivateDirectory(dir);
    SecretKey master = SecretKey::random();
    // The header goes last: a directory without one is recognizably incomplete.
    SecretKey policyKey = master.derive("policy.vault"), indexKey = master.derive("index.vault");
    writeFileAtomic(dir / "policy.vault", seal(policyKey, "policy.vault", Policy(kdf).serialize()));
    writeFileAtomic(dir / "index.vault", seal(indexKey, "index.vault", Index(dim, model).serialize()));
    writeHeader(dir, passphrase, master, kdf);
    AuditLog log(dir, master);
    log.initialize();
    log.append("operator", "vault.create");
}

Vault::Vault(const fs::path& dir, std::string_view passphrase) : dir_(dir) {
    if (!fs::exists(dir / "vault.json")) throw Error("no vault at " + dir.string());
    KdfParams kdf;
    Salt salt;
    Bytes wrapped;
    try {
        auto j = ordered_json::parse(readTextFile(dir / "vault.json"));
        if (j.at("format").get<int>() != kFormat || j.at("kdf").get<std::string>() != "argon2id")
            throw Error("unsupported vault format");
        kdf.memoryKiB = j.at("memory_kib").get<uint32_t>();
        kdf.passes = j.at("passes").get<uint32_t>();
        Bytes s = fromHex(j.at("salt").get<std::string>());
        if (s.size() != salt.size()) throw Error("vault header is damaged");
        std::copy(s.begin(), s.end(), salt.begin());
        wrapped = fromHex(j.at("wrapped_key").get<std::string>());
    } catch (const nlohmann::json::exception&) {
        throw Error("vault header is damaged");
    }
    SecretKey kek = argon2id(passphrase, salt, kdf);
    Bytes key;
    try {
        key = unseal(kek, headerContext(kdf, salt), wrapped);
    } catch (const Error&) {
        throw Error("cannot unlock the vault: wrong passphrase, or the header was modified");
    }
    master_ = SecretKey::from(key);
    wipe(key.data(), key.size());
    audit_ = std::make_unique<AuditLog>(dir_, master_);
}

void Vault::changePassphrase(std::string_view next) {
    KdfParams kdf;
    writeHeader(dir_, next, master_, kdf);
    audit_->append("operator", "vault.passphrase");
}

std::string Vault::versionOf(const char* name) const {
    for (int attempt = 0; attempt < 5; ++attempt) {  // tolerate an update replacing the file right now
        std::ifstream f(dir_ / name, std::ios::binary);
        uint8_t nonce[24];
        if (f && f.read(reinterpret_cast<char*>(nonce), sizeof nonce)) return toHex(nonce);
    }
    throw Error(std::string("cannot read ") + name);
}

void Vault::save(const char* name, std::span<const uint8_t> plain) const {
    writeFileAtomic(dir_ / name, seal(master_.derive(name), name, plain));
}
Bytes Vault::load(const char* name) const {
    try {
        return unseal(master_.derive(name), name, readFile(dir_ / name));
    } catch (const Error& e) {
        throw Error(std::string(name) + ": " + e.what());
    }
}

Policy Vault::loadPolicy() const {
    Bytes b = load("policy.vault");
    Policy p = Policy::deserialize(b);
    wipe(b.data(), b.size());
    return p;
}

std::shared_ptr<const Index> Vault::loadIndex(ThreadPool& pool) const {
    Bytes b = load("index.vault");
    auto index = Index::deserialize(b, pool);
    wipe(b.data(), b.size());
    return index;
}

void Vault::updatePolicy(const std::function<void(Policy&)>& change) {
    FileLock lock(dir_ / "vault.lock");
    Policy p = loadPolicy();
    change(p);
    save("policy.vault", p.serialize());
}

void Vault::updateIndex(ThreadPool& pool, const std::function<std::shared_ptr<const Index>(const Index&)>& change) {
    FileLock lock(dir_ / "vault.lock");
    auto next = change(*loadIndex(pool));
    save("index.vault", next->serialize());
}

}  // namespace vs
