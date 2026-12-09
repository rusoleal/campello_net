#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace systems::leal::campello_net::crypto {

using Bytes32 = std::array<std::uint8_t, 32>;

/// @brief X25519 (RFC 7748): `scalar` times the point with u-coordinate `u`.
/// The scalar is clamped and bit 255 of `u` ignored, as the RFC says. All
/// zeros for a low-order point: callers that need a shared secret must
/// reject that (see `is_zero`).
Bytes32 x25519(std::span<const std::uint8_t, 32> scalar, std::span<const std::uint8_t, 32> u) noexcept;

/// @brief The X25519 public key of `private_key` (its multiple of the base point).
Bytes32 x25519_public_key(std::span<const std::uint8_t, 32> private_key) noexcept;

/// @brief Elligator2 onto Curve25519 (RFC 9380's map_to_curve_elligator2,
/// Z = 2): the u-coordinate of the point that the field element `r`
/// (little-endian, bit 255 ignored) maps to.
Bytes32 elligator2_curve25519(std::span<const std::uint8_t, 32> r) noexcept;

/// @brief SHA-512.
std::array<std::uint8_t, 64> sha512(std::span<const std::uint8_t> data) noexcept;

/// @brief True if every byte is zero, in time that doesn't depend on them.
bool is_zero(std::span<const std::uint8_t> bytes) noexcept;

/// @brief Overwrites `bytes` with zeros in a way the compiler won't remove.
void wipe(std::span<std::uint8_t> bytes) noexcept;

} // namespace systems::leal::campello_net::crypto
