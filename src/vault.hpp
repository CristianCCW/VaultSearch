// The on-disk vault: one directory whose index, policy and audit log are encrypted.
#pragma once
#include <functional>
#include <memory>

#include "audit.hpp"
#include "index.hpp"
#include "policy.hpp"

namespace vs {

class Vault {
public:
    static constexpr int kFormat = 2;
    static void create(const std::filesystem::path& dir, std::string_view passphrase, const Digest& model, size_t dim,
                       const KdfParams& kdf = {}, const std::filesystem::path& stateDir = userStateDirectory());
    // `stateDir` lies outside the vault and holds the witness against rollback (see audit.hpp).
    Vault(const std::filesystem::path& dir, std::string_view passphrase,
          const std::filesystem::path& stateDir = userStateDirectory());
    void changePassphrase(std::string_view next);

    Policy loadPolicy() const;
    std::shared_ptr<const Index> loadIndex(ThreadPool& pool) const;
    // Runs load-modify-save under a lock shared by all processes.
    void updatePolicy(const std::function<void(Policy&)>& change);
    void updateIndex(ThreadPool& pool, const std::function<std::shared_ptr<const Index>(const Index&)>& change);

    // Changes on every save (it is the file's random nonce), so a server notices updates.
    std::string policyVersion() const { return versionOf("policy.vault"); }
    std::string indexVersion() const { return versionOf("index.vault"); }

    AuditLog& audit() { return *audit_; }

private:
    std::string versionOf(const char* name) const;
    static std::string versionIn(std::span<const uint8_t> sealed);
    void save(const char* name, std::span<const uint8_t> plain) const;
    Bytes load(const char* name) const;

    std::filesystem::path dir_;
    SecretKey master_;
    std::unique_ptr<AuditLog> audit_;
};

}  // namespace vs
