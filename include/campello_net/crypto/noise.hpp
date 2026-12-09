#pragma once

#include <campello_net/crypto/curve25519.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace systems::leal::campello_net::crypto {

/// @brief The Noise handshake `Noise_NNpsk0_25519_ChaChaPoly_SHA256`
/// (the Noise Protocol Framework, revision 34):
///
///     -> psk, e
///     <- e, ee
///
/// Both sides know a 32-byte pre-shared key; each sends a fresh X25519 key.
/// The initiator writes message 1 and reads message 2; the responder reads
/// message 1 and writes message 2. Then split() gives the two transport keys.
class NoiseNNpsk0 {
public:
    enum class Role : std::uint8_t { initiator, responder };

    /// `prologue`: data both sides must agree on; never sent, but a
    /// mismatch fails the handshake.
    NoiseNNpsk0(Role role, std::span<const std::uint8_t, 32> psk, std::span<const std::uint8_t> prologue);
    ~NoiseNNpsk0();
    NoiseNNpsk0(const NoiseNNpsk0&) = delete;
    NoiseNNpsk0& operator=(const NoiseNNpsk0&) = delete;

    /// @brief For tests: this ephemeral private key in place of a random one.
    void set_ephemeral(std::span<const std::uint8_t, 32> private_key) noexcept;

    /// @brief The next handshake message, carrying `payload` (encrypted).
    /// Empty if it isn't this side's turn.
    std::vector<std::uint8_t> write_message(std::span<const std::uint8_t> payload = {});

    /// @brief Reads the other side's handshake message: its payload, or
    /// nothing if it isn't one (wrong key or prologue, tampered, a
    /// low-order key, not this side's turn). After a failure the handshake
    /// is over: start again with a new object.
    std::optional<std::vector<std::uint8_t>> read_message(std::span<const std::uint8_t> message);

    [[nodiscard]] bool complete() const noexcept {
        return step_ == 2;
    }
    [[nodiscard]] bool failed() const noexcept {
        return failed_;
    }
    [[nodiscard]] const Bytes32& handshake_hash() const noexcept {
        return h_;
    }

    /// @brief Once complete: (initiator → responder, responder → initiator)
    /// keys, for a ChaCha20-Poly1305 transport.
    [[nodiscard]] std::pair<Bytes32, Bytes32> split() const noexcept;

private:
    Role role_;
    int step_ = 0; ///< Handshake messages done.
    bool failed_ = false;
    Bytes32 ck_{};
    Bytes32 h_{};
    Bytes32 k_{};
    bool has_k_ = false;
    std::uint64_t n_ = 0;
    Bytes32 e_{}; ///< Our ephemeral private key.
    Bytes32 e_pub_{};
    Bytes32 re_{}; ///< Theirs, public.
    Bytes32 psk_{};

    void mix_hash(std::span<const std::uint8_t> data) noexcept;
    void mix_key(std::span<const std::uint8_t> ikm) noexcept;
    void mix_key_and_hash(std::span<const std::uint8_t> ikm) noexcept;
    void encrypt_and_hash(std::span<const std::uint8_t> plaintext, std::vector<std::uint8_t>& out);
    bool decrypt_and_hash(std::span<const std::uint8_t> ciphertext, std::vector<std::uint8_t>& out);
};

} // namespace systems::leal::campello_net::crypto
