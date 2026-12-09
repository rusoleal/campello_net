#pragma once

#include <cstdint>
#include <span>

namespace systems::leal::campello_net::crypto {

/// @brief Fills `out` with cryptographically secure random bytes from the OS:
/// arc4random_buf (Apple, Android), getrandom (Linux), BCryptGenRandom
/// (Windows), getentropy (Emscripten: crypto.getRandomValues).
///
/// Aborts the process if the OS can't provide them: nothing that needs
/// secret keys can carry on without.
void random_bytes(std::span<std::uint8_t> out) noexcept;

} // namespace systems::leal::campello_net::crypto
