#include "campello_net/crypto/curve25519.hpp"

#include "third_party/monocypher/monocypher-ed25519.h"
#include "third_party/monocypher/monocypher.h"

namespace systems::leal::campello_net::crypto {

namespace {

/// p = 2^255 - 19, little-endian.
constexpr Bytes32 P = {0xed, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                       0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f};

/// out = a - b; the borrow out of the top byte (1 if a < b).
std::uint8_t subtract(Bytes32& out, const Bytes32& a, const Bytes32& b) noexcept {
    unsigned borrow = 0;
    for (std::size_t i = 0; i < 32; ++i) {
        const unsigned d = unsigned{a[i]} - unsigned{b[i]} - borrow;
        out[i] = static_cast<std::uint8_t>(d & 0xffu);
        borrow = (d >> 8) & 1u;
    }
    return static_cast<std::uint8_t>(borrow);
}

/// out = mask ? a : out, mask all ones or all zeros.
void select(Bytes32& out, const Bytes32& a, std::uint8_t mask) noexcept {
    for (std::size_t i = 0; i < 32; ++i) {
        out[i] = static_cast<std::uint8_t>((a[i] & mask) | (out[i] & static_cast<std::uint8_t>(~mask)));
    }
}

} // namespace

Bytes32 x25519(std::span<const std::uint8_t, 32> scalar, std::span<const std::uint8_t, 32> u) noexcept {
    Bytes32 out;
    crypto_x25519(out.data(), scalar.data(), u.data());
    return out;
}

Bytes32 x25519_public_key(std::span<const std::uint8_t, 32> private_key) noexcept {
    Bytes32 out;
    crypto_x25519_public_key(out.data(), private_key.data());
    return out;
}

Bytes32 elligator2_curve25519(std::span<const std::uint8_t, 32> r_bytes) noexcept {
    // Monocypher's map reads 254 bits, RFC 9380's takes any field element.
    // The map depends only on r^2, so reduce r mod p and, if it's 2^254 or
    // more, use p - r (same square, below 2^254). Constant time: r may
    // come from a password.
    Bytes32 r;
    for (std::size_t i = 0; i < 32; ++i)
        r[i] = r_bytes[i];
    r[31] &= 0x7f;
    Bytes32 t;
    const std::uint8_t below_p = subtract(t, r, P);
    select(r, t, static_cast<std::uint8_t>(below_p - 1u)); // r >= p: r - p
    subtract(t, P, r);
    select(r, t, static_cast<std::uint8_t>(0u - ((r[31] >> 6) & 1u))); // r >= 2^254: p - r
    Bytes32 out;
    crypto_elligator_map(out.data(), r.data());
    crypto_wipe(r.data(), r.size());
    crypto_wipe(t.data(), t.size());
    return out;
}

std::array<std::uint8_t, 64> sha512(std::span<const std::uint8_t> data) noexcept {
    std::array<std::uint8_t, 64> out;
    crypto_sha512(out.data(), data.data(), data.size());
    return out;
}

bool is_zero(std::span<const std::uint8_t> bytes) noexcept {
    unsigned acc = 0;
    for (const std::uint8_t b : bytes)
        acc |= b;
    return acc == 0;
}

void wipe(std::span<std::uint8_t> bytes) noexcept {
    crypto_wipe(bytes.data(), bytes.size());
}

} // namespace systems::leal::campello_net::crypto
