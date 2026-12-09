#pragma once

#include <campello_net/crypto/curve25519.hpp>
#include <campello_net/crypto/noise.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/// Pairing two devices with a short code, then encrypted sessions between
/// them (PAIRING_PROPOSAL.md).
///
/// - **Pairing**, once: the responder (a viewer) shows a code; the initiator
///   (the app) is given it. One message each way (CPace with X25519 and
///   SHA-512) gives both the same 32-byte pairing key if, and only if, the
///   codes matched. Someone watching can't test codes offline; someone
///   pretending gets one guess per attempt.
/// - **Sessions**, every connection, the first included: one message each
///   way (Noise NNpsk0 with the pairing key) gives fresh keys for
///   `transport::EncryptedTransport`. A wrong key, so a wrong code at
///   pairing, fails at the responder on the first message.
///
/// Socket-free: each side makes and reads bytes, which the caller carries
/// over its transport (reliable and ordered) before wrapping that transport
/// in `EncryptedTransport` with the session keys. The caller keeps the
/// pairing keys, limits attempts and shows the code.
///
/// ```
/// initiator (app)                      responder (viewer)
///   PairingInitiator::start()   ─────▶   PairingResponder::reply()
///   PairingInitiator::finish()  ◀─────
///   SessionInitiator::start()   ─────▶   SessionResponder::reply()   (wrong code: nothing)
///   SessionInitiator::finish()  ◀─────
///   EncryptedTransport(inner, keys.initiator_to_responder, keys.responder_to_initiator)
/// ```
namespace systems::leal::campello_net::pairing {

using Key = crypto::Bytes32;

/// Ids name each side to the other (stable, e.g. a device id), 1 to 255 bytes.
inline constexpr std::size_t MAX_ID = 255;

enum class MessageType : std::uint8_t {
    pair_start = 1,
    pair_reply = 2,
    session_start = 3,
    session_reply = 4,
};

/// @brief What a message is, by its header; nothing if it isn't one of ours.
std::optional<MessageType> message_type(std::span<const std::uint8_t> message) noexcept;

/// @brief A random code of `digits` decimal digits ("042917"), for a
/// responder to show.
std::string random_code(std::size_t digits = 6);

/// @brief The other side's id and the key both sides now hold.
struct Paired {
    std::string peer_id;
    Key key{};
};

/// @brief The keys for `EncryptedTransport`: the initiator is its client.
struct SessionKeys {
    Key initiator_to_responder{};
    Key responder_to_initiator{};
};

// ── Pairing ──────────────────────────────────────────────────────────────────

/// @brief The side that's given the code (the app).
class PairingInitiator {
public:
    PairingInitiator(std::string_view code, std::string_view my_id);
    ~PairingInitiator();
    PairingInitiator(const PairingInitiator&) = delete;
    PairingInitiator& operator=(const PairingInitiator&) = delete;

    /// @brief The first message, to the responder.
    std::vector<std::uint8_t> start();

    /// @brief Reads the responder's reply: its id and the pairing key, or
    /// nothing for a malformed reply. Whether the codes matched shows in the
    /// first session: keep the key only once that succeeds.
    std::optional<Paired> finish(std::span<const std::uint8_t> reply);

private:
    std::string code_;
    std::string id_;
    std::array<std::uint8_t, 16> sid_{};
    Key scalar_{};
    Key share_{};
    bool started_ = false;
};

/// @brief The side that shows the code (a viewer).
class PairingResponder {
public:
    PairingResponder(std::string_view code, std::string_view my_id);
    ~PairingResponder();
    PairingResponder(const PairingResponder&) = delete;
    PairingResponder& operator=(const PairingResponder&) = delete;

    /// @brief The reply to a pair start, or nothing if it isn't a valid one.
    /// Then result() holds the initiator's id and the pairing key, right only
    /// if the codes matched: keep it once a session with it succeeds.
    std::optional<std::vector<std::uint8_t>> reply(std::span<const std::uint8_t> start);

    [[nodiscard]] const std::optional<Paired>& result() const noexcept {
        return result_;
    }

private:
    std::string code_;
    std::string id_;
    std::optional<Paired> result_;
};

// ── Sessions ─────────────────────────────────────────────────────────────────

/// @brief The side that connects (the app).
class SessionInitiator {
public:
    SessionInitiator(const Key& pairing_key, std::string_view my_id, std::string_view peer_id);

    /// @brief The first message, to the responder.
    std::vector<std::uint8_t> start();

    /// @brief Reads the reply: the session keys, or nothing if it isn't one
    /// from a responder holding the same pairing key.
    std::optional<SessionKeys> finish(std::span<const std::uint8_t> reply);

private:
    std::string id_;
    crypto::NoiseNNpsk0 noise_;
};

/// @brief The side that accepts (a viewer).
class SessionResponder {
public:
    /// @brief The initiator's id in a session start, to look up its pairing
    /// key; nothing if the message isn't a session start.
    static std::optional<std::string> initiator_id(std::span<const std::uint8_t> start);

    SessionResponder(const Key& pairing_key, std::string_view my_id);

    /// @brief The reply to a session start, or nothing if it doesn't prove
    /// the same pairing key (a wrong code at pairing, an impostor, a mangled
    /// message). Then keys() holds the session keys.
    std::optional<std::vector<std::uint8_t>> reply(std::span<const std::uint8_t> start);

    [[nodiscard]] const std::optional<SessionKeys>& keys() const noexcept {
        return keys_;
    }

private:
    Key key_;
    std::string id_;
    std::optional<SessionKeys> keys_;
};

} // namespace systems::leal::campello_net::pairing
