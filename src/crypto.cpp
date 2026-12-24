#include "crypto.hpp"

#include <algorithm>
#include <cstring>
#include <memory>

extern "C" {
#include "monocypher.h"
}

namespace vs {
namespace {
const uint8_t* bytes(std::string_view s) { return reinterpret_cast<const uint8_t*>(s.data()); }
}  // namespace

void wipe(void* p, size_t n) {
    if (n) crypto_wipe(p, n);
}

bool constantTimeEqual(const Digest& a, const Digest& b) { return crypto_verify32(a.data(), b.data()) == 0; }

Digest blake2b(std::span<const uint8_t> data) {
    Digest d;
    crypto_blake2b(d.data(), d.size(), data.data(), data.size());
    return d;
}
Digest blake2b(std::string_view data) { return blake2b(std::span(bytes(data), data.size())); }

std::string toHex(std::span<const uint8_t> b) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string s;
    s.reserve(b.size() * 2);
    for (uint8_t v : b) {
        s += kDigits[v >> 4];
        s += kDigits[v & 15];
    }
    return s;
}

Bytes fromHex(std::string_view s) {
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        throw Error("malformed hex data");
    };
    if (s.size() % 2) throw Error("malformed hex data");
    Bytes b(s.size() / 2);
    for (size_t i = 0; i < b.size(); ++i) b[i] = static_cast<uint8_t>(nibble(s[2 * i]) << 4 | nibble(s[2 * i + 1]));
    return b;
}

SecretKey SecretKey::random() {
    SecretKey k;
    randomBytes(k.k_);
    return k;
}

SecretKey SecretKey::from(std::span<const uint8_t> b) {
    if (b.size() != size()) throw Error("bad key length");
    SecretKey k;
    std::copy(b.begin(), b.end(), k.k_.begin());
    return k;
}

SecretKey SecretKey::derive(std::string_view purpose) const {
    SecretKey k;
    crypto_blake2b_keyed(k.k_.data(), k.k_.size(), k_.data(), k_.size(), bytes(purpose), purpose.size());
    return k;
}

void KdfParams::check() const {
    if (memoryKiB < 8 || memoryKiB > (1u << 22) || passes < 1 || passes > 100)
        throw Error("password hashing parameters out of range");
}

SecretKey argon2id(std::string_view password, const Salt& salt, const KdfParams& p) {
    p.check();
    // Monocypher wants 64-bit alignment.
    auto work = std::make_unique_for_overwrite<uint64_t[]>(static_cast<size_t>(p.memoryKiB) * 128);
    crypto_argon2_config cfg{};
    cfg.algorithm = CRYPTO_ARGON2_ID;
    cfg.nb_blocks = p.memoryKiB;
    cfg.nb_passes = p.passes;
    cfg.nb_lanes = 1;
    crypto_argon2_inputs in{};
    in.pass = bytes(password);
    in.pass_size = static_cast<uint32_t>(password.size());
    in.salt = salt.data();
    in.salt_size = static_cast<uint32_t>(salt.size());
    std::array<uint8_t, 32> out;
    crypto_argon2(out.data(), static_cast<uint32_t>(out.size()), work.get(), cfg, in, crypto_argon2_no_extras);
    SecretKey k = SecretKey::from(out);
    wipe(out.data(), out.size());
    return k;
}

Bytes seal(const SecretKey& key, std::string_view context, std::span<const uint8_t> plain) {
    Bytes out(kSealOverhead + plain.size());
    randomBytes(std::span(out).first(24));
    crypto_aead_lock(out.data() + kSealOverhead, out.data() + 24, key.data(), out.data(), bytes(context), context.size(),
                     plain.data(), plain.size());
    return out;
}

Bytes unseal(const SecretKey& key, std::string_view context, std::span<const uint8_t> in) {
    if (in.size() < kSealOverhead) throw Error("sealed data is truncated");
    Bytes out(in.size() - kSealOverhead);
    if (crypto_aead_unlock(out.data(), in.data() + 24, key.data(), in.data(), bytes(context), context.size(),
                           in.data() + kSealOverhead, out.size()) != 0)
        throw Error("authentication failed: wrong key, or the data was modified");
    return out;
}

}  // namespace vs
