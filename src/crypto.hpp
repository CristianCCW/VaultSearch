// Thin, misuse-resistant wrappers over Monocypher (XChaCha20-Poly1305, BLAKE2b, Argon2id).
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "platform.hpp"

namespace vs {

using Digest = std::array<uint8_t, 32>;

void wipe(void* p, size_t n);
inline void wipe(std::string& s) { wipe(s.data(), s.size()); }
bool constantTimeEqual(const Digest& a, const Digest& b);

Digest blake2b(std::span<const uint8_t> data);
Digest blake2b(std::string_view data);

std::string toHex(std::span<const uint8_t> b);
Bytes fromHex(std::string_view s);  // throws on malformed input

// 256-bit key, erased from memory on destruction.
class SecretKey {
public:
    SecretKey() = default;
    ~SecretKey() { wipe(k_.data(), k_.size()); }
    SecretKey(const SecretKey&) = default;
    SecretKey& operator=(const SecretKey&) = default;

    static SecretKey random();
    static SecretKey from(std::span<const uint8_t> bytes);
    SecretKey derive(std::string_view purpose) const;  // independent subkey per purpose
    const uint8_t* data() const { return k_.data(); }
    static constexpr size_t size() { return 32; }

private:
    std::array<uint8_t, 32> k_{};
};

struct KdfParams {
    uint32_t memoryKiB = 65536;
    uint32_t passes = 3;
    void check() const;  // rejects absurd values read from disk
};
using Salt = std::array<uint8_t, 16>;

SecretKey argon2id(std::string_view password, const Salt& salt, const KdfParams& p);

// Output: 24-byte random nonce, 16-byte tag, ciphertext. `context` is authenticated, not stored.
constexpr size_t kSealOverhead = 40;
Bytes seal(const SecretKey& key, std::string_view context, std::span<const uint8_t> plain);
// Throws Error when the key is wrong or a single bit of the data or context differs.
Bytes unseal(const SecretKey& key, std::string_view context, std::span<const uint8_t> sealed);

}  // namespace vs
