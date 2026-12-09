#pragma once

#include <array>
#include <campello_net/crypto/curve25519.hpp>
#include <cstdint>
#include <span>
#include <vector>

/// CPace with X25519 and SHA-512 (draft-irtf-cfrg-cpace-16, "CPACE-X25519-SHA512"),
/// in the initiator-responder setting. The building blocks; `pairing::` puts
/// them together into messages.
namespace systems::leal::campello_net::crypto::cpace {

/// @brief LEB128 length, then the bytes.
void append_lv(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> bytes);

/// @brief generator_string(DSI, PRS, CI, sid, 128).
std::vector<std::uint8_t> generator_string(std::span<const std::uint8_t> prs, std::span<const std::uint8_t> ci,
                                           std::span<const std::uint8_t> sid);

/// @brief G_X25519.calculate_generator: the point the password, channel and
/// session map to.
Bytes32 calculate_generator(std::span<const std::uint8_t> prs, std::span<const std::uint8_t> ci,
                            std::span<const std::uint8_t> sid) noexcept;

/// @brief ISK = H(lv_cat("CPace255_ISK", sid, K) || transcript_ir(Ya, ADa, Yb, ADb)).
std::array<std::uint8_t, 64> isk(std::span<const std::uint8_t> sid, std::span<const std::uint8_t, 32> k,
                                 std::span<const std::uint8_t, 32> ya, std::span<const std::uint8_t> ada,
                                 std::span<const std::uint8_t, 32> yb, std::span<const std::uint8_t> adb);

} // namespace systems::leal::campello_net::crypto::cpace
