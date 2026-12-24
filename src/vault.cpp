#include "vault.hpp"

#include <fstream>

#include "json.hpp"

namespace fs = std::filesystem;
using nlohmann::ordered_json;

namespace vs {
namespace {

std::string headerContext(const KdfParams& kdf, const Salt& salt) {
    return "vaultsearch-header:" + std::to_string(Vault::kFormat) + ":" + std::to_string(kdf.memoryKiB) + ":" +
           std::to_string(kdf.passes) + ":" + toHex(salt);
}

void writeHeader(const fs::path& dir, std::string_view passphrase, const SecretKey& master, const KdfParams& kdf) {
    if (passphrase.size() < Policy::kMinPassword)
        throw Error("the vault passphrase must have at least " + std::to_string(Policy::kMinPassword) + " characters");
    Salt salt;
    randomBytes(salt);
    SecretKey kek = argon2id(passphrase, salt, kdf);
    ordered_json j;
    j["format"] = Vault::kFormat;
    j["kdf"] = "argon2id";
    j["memory_kib"] = kdf.memoryKiB;
    j["passes"] = kdf.passes;
    j["salt"] = toHex(salt);
    j["wrapped_key"] = toHex(seal(kek, headerContext(kdf, salt), std::span(master.data(), master.size())));
    std::string s = j.dump(2) + "\n";
    writeFileAtomic(dir / "vault.json", std::span(reinterpret_cast<const uint8_t*>(s.data()), s.size()));
}

}  // namespace

void Vault::create(const fs::path& dir, std::string_view passphrase, const Digest& model, size_t dim, const KdfParams& kdf,
                   const fs::path& stateDir) {
    if (fs::exists(dir) && !fs::is_empty(dir)) throw Error("directory is not empty: " + dir.string());
    if (passphrase.size() < Policy::kMinPassword)
        throw Error("the vault passphrase must have at least " + std::to_string(Policy::kMinPassword) + " characters");
    createPrivateDirectory(dir);
    SecretKey master = SecretKey::random();
    AuditLog log(dir, master, stateDir);
    log.initialize();
    log.append("operator", "vault.create");
    auto store = [&](const char* name, const Bytes& plain) {
        Bytes sealed = seal(master.derive(name), name, plain);
        writeFileAtomic(dir / name, sealed);
        log.finishSave(name, versionIn(sealed));
    };
    store("policy.vault", Policy(kdf).serialize());
    store("index.vault", Index(dim, model).serialize());
    writeHeader(dir, passphrase, master, kdf);  // last: a directory without one is recognizably incomplete
}

Vault::Vault(const fs::path& dir, std::string_view passphrase, const fs::path& stateDir) : dir_(dir) {
    if (!fs::exists(dir / "vault.json")) throw Error("no vault at " + dir.string());
    KdfParams kdf;
    Salt salt;
    Bytes wrapped;
    try {
        auto j = ordered_json::parse(readTextFile(dir / "vault.json"));
        if (j.at("format").get<int>() != kFormat || j.at("kdf").get<std::string>() != "argon2id")
            throw Error("this vault was made by a different version of VaultSearch");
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
    audit_ = std::make_unique<AuditLog>(dir_, master_, stateDir);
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

std::string Vault::versionIn(std::span<const uint8_t> sealed) {
    if (sealed.size() < kSealOverhead) throw Error("sealed data is truncated");
    return toHex(sealed.first(24));  // the random nonce
}

void Vault::save(const char* name, std::span<const uint8_t> plain) const {
    Bytes sealed = seal(master_.derive(name), name, plain);
    const std::string next = versionIn(sealed), now = versionOf(name);
    // Settle a save that was interrupted after the file was replaced.
    if (audit_->fileVersion(name).pending == now) audit_->finishSave(name, now);
    audit_->beginSave(name, next);
    writeFileAtomic(dir_ / name, sealed);
    audit_->finishSave(name, next);
}

Bytes Vault::load(const char* name) const {
    for (int attempt = 0;; ++attempt) {
        Bytes sealed = readFile(dir_ / name), plain;
        try {
            plain = unseal(master_.derive(name), name, sealed);
        } catch (const Error& e) {
            throw Error(std::string(name) + ": " + e.what());
        }
        if (audit_->fileVersion(name).accepts(versionIn(sealed))) return plain;
        wipe(plain.data(), plain.size());
        // Another process may have saved between the two reads; an old copy stays wrong.
        if (attempt == 4) throw Error(std::string(name) + ": this is not the latest version; it was replaced by an older copy");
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
