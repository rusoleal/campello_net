#include "campello_net/pairing.hpp"

#include "campello_net/crypto/cpace.hpp"
#include "campello_net/crypto/hmac_sha256.hpp"
#include "campello_net/crypto/random.hpp"

#include <algorithm>

namespace systems::leal::campello_net::pairing {

namespace {

constexpr std::uint8_t VERSION = 1;
constexpr std::size_t SID_SIZE = 16;
constexpr std::size_t NOISE_MESSAGE = 32 + 16; // a key and an empty payload's tag

std::span<const std::uint8_t> bytes(std::string_view s) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

constexpr std::string_view CPACE_CI = "campello_net pairing v1";
constexpr std::string_view KEY_INFO = "campello_net pairing key v1";
constexpr std::string_view SESSION_PROLOGUE = "campello_net session v1";

bool valid_id(std::string_view id) noexcept {
    return !id.empty() && id.size() <= MAX_ID;
}

void header(std::vector<std::uint8_t>& out, MessageType type) {
    out.push_back(static_cast<std::uint8_t>(type));
    out.push_back(VERSION);
}

void append_id(std::vector<std::uint8_t>& out, std::string_view id) {
    out.push_back(static_cast<std::uint8_t>(id.size()));
    out.insert(out.end(), id.begin(), id.end());
}

/// Reads an id at `at`, moving past it.
std::optional<std::string> read_id(std::span<const std::uint8_t> m, std::size_t& at) {
    if (at >= m.size())
        return std::nullopt;
    const std::size_t n = m[at++];
    if (n == 0 || m.size() - at < n)
        return std::nullopt;
    std::string id(reinterpret_cast<const char*>(m.data() + at), n);
    at += n;
    return id;
}

bool is(std::span<const std::uint8_t> m, MessageType type) noexcept {
    return m.size() >= 2 && m[0] == static_cast<std::uint8_t>(type) && m[1] == VERSION;
}

std::vector<std::uint8_t> session_prologue(std::string_view initiator, std::string_view responder) {
    std::vector<std::uint8_t> out;
    crypto::cpace::append_lv(out, bytes(SESSION_PROLOGUE));
    crypto::cpace::append_lv(out, bytes(initiator));
    crypto::cpace::append_lv(out, bytes(responder));
    return out;
}

Key pairing_key(std::span<const std::uint8_t> sid, const std::array<std::uint8_t, 64>& isk) {
    Key key;
    crypto::hkdf_sha256(sid, isk, bytes(KEY_INFO), key);
    return key;
}

SessionKeys session_keys(const crypto::NoiseNNpsk0& noise) {
    const auto [i2r, r2i] = noise.split();
    return SessionKeys{i2r, r2i};
}

} // namespace

std::optional<MessageType> message_type(std::span<const std::uint8_t> message) noexcept {
    for (const MessageType t :
         {MessageType::pair_start, MessageType::pair_reply, MessageType::session_start, MessageType::session_reply}) {
        if (is(message, t))
            return t;
    }
    return std::nullopt;
}

std::string random_code(std::size_t digits) {
    std::string code;
    while (code.size() < digits) {
        std::uint8_t b[16];
        crypto::random_bytes(b);
        for (const std::uint8_t v : b) {
            if (v < 250 && code.size() < digits)
                code += static_cast<char>('0' + v % 10); // 250: no bias
        }
    }
    return code;
}

// ── Pairing ──────────────────────────────────────────────────────────────────

PairingInitiator::PairingInitiator(std::string_view code, std::string_view my_id) : code_(code), id_(my_id) {}

PairingInitiator::~PairingInitiator() {
    crypto::wipe(scalar_);
    crypto::wipe({reinterpret_cast<std::uint8_t*>(code_.data()), code_.size()});
}

std::vector<std::uint8_t> PairingInitiator::start() {
    if (!valid_id(id_))
        return {};
    crypto::random_bytes(sid_);
    crypto::random_bytes(scalar_);
    const Key g = crypto::cpace::calculate_generator(bytes(code_), bytes(CPACE_CI), sid_);
    share_ = crypto::x25519(scalar_, g);
    started_ = true;
    std::vector<std::uint8_t> out;
    header(out, MessageType::pair_start);
    out.insert(out.end(), sid_.begin(), sid_.end());
    out.insert(out.end(), share_.begin(), share_.end());
    append_id(out, id_);
    return out;
}

std::optional<Paired> PairingInitiator::finish(std::span<const std::uint8_t> reply) {
    if (!started_ || !is(reply, MessageType::pair_reply) || reply.size() < 2 + 32)
        return std::nullopt;
    Key theirs;
    std::copy_n(reply.begin() + 2, 32, theirs.begin());
    std::size_t at = 2 + 32;
    auto peer = read_id(reply, at);
    if (!peer || at != reply.size())
        return std::nullopt;
    Key k = crypto::x25519(scalar_, theirs);
    if (crypto::is_zero(k))
        return std::nullopt; // a low-order point: abort, as CPace says
    auto isk = crypto::cpace::isk(sid_, k, share_, bytes(id_), theirs, bytes(*peer));
    Paired paired{std::move(*peer), pairing_key(sid_, isk)};
    crypto::wipe(k);
    crypto::wipe(isk);
    crypto::wipe(scalar_);
    started_ = false;
    return paired;
}

PairingResponder::PairingResponder(std::string_view code, std::string_view my_id) : code_(code), id_(my_id) {}

PairingResponder::~PairingResponder() {
    crypto::wipe({reinterpret_cast<std::uint8_t*>(code_.data()), code_.size()});
    if (result_)
        crypto::wipe(result_->key);
}

std::optional<std::vector<std::uint8_t>> PairingResponder::reply(std::span<const std::uint8_t> start) {
    if (!valid_id(id_) || !is(start, MessageType::pair_start) || start.size() < 2 + SID_SIZE + 32)
        return std::nullopt;
    const auto sid = start.subspan(2, SID_SIZE);
    Key theirs;
    std::copy_n(start.begin() + 2 + SID_SIZE, 32, theirs.begin());
    std::size_t at = 2 + SID_SIZE + 32;
    auto peer = read_id(start, at);
    if (!peer || at != start.size())
        return std::nullopt;

    Key scalar;
    crypto::random_bytes(scalar);
    const Key g = crypto::cpace::calculate_generator(bytes(code_), bytes(CPACE_CI), sid);
    const Key mine = crypto::x25519(scalar, g);
    Key k = crypto::x25519(scalar, theirs);
    crypto::wipe(scalar);
    if (crypto::is_zero(k))
        return std::nullopt;
    auto isk = crypto::cpace::isk(sid, k, theirs, bytes(*peer), mine, bytes(id_));
    result_ = Paired{std::move(*peer), pairing_key(sid, isk)};
    crypto::wipe(k);
    crypto::wipe(isk);

    std::vector<std::uint8_t> out;
    header(out, MessageType::pair_reply);
    out.insert(out.end(), mine.begin(), mine.end());
    append_id(out, id_);
    return out;
}

// ── Sessions ─────────────────────────────────────────────────────────────────

SessionInitiator::SessionInitiator(const Key& pairing_key, std::string_view my_id, std::string_view peer_id)
    : id_(my_id), noise_(crypto::NoiseNNpsk0::Role::initiator, pairing_key, session_prologue(my_id, peer_id)) {}

std::vector<std::uint8_t> SessionInitiator::start() {
    if (!valid_id(id_))
        return {};
    std::vector<std::uint8_t> out;
    header(out, MessageType::session_start);
    append_id(out, id_);
    const auto noise = noise_.write_message();
    if (noise.empty())
        return {};
    out.insert(out.end(), noise.begin(), noise.end());
    return out;
}

std::optional<SessionKeys> SessionInitiator::finish(std::span<const std::uint8_t> reply) {
    if (!is(reply, MessageType::session_reply) || reply.size() != 2 + NOISE_MESSAGE)
        return std::nullopt;
    if (!noise_.read_message(reply.subspan(2)))
        return std::nullopt;
    return session_keys(noise_);
}

std::optional<std::string> SessionResponder::initiator_id(std::span<const std::uint8_t> start) {
    if (!is(start, MessageType::session_start))
        return std::nullopt;
    std::size_t at = 2;
    auto id = read_id(start, at);
    if (!id || start.size() - at != NOISE_MESSAGE)
        return std::nullopt;
    return id;
}

SessionResponder::SessionResponder(const Key& pairing_key, std::string_view my_id) : key_(pairing_key), id_(my_id) {}

std::optional<std::vector<std::uint8_t>> SessionResponder::reply(std::span<const std::uint8_t> start) {
    const auto peer = initiator_id(start);
    if (!peer || !valid_id(id_))
        return std::nullopt;
    crypto::NoiseNNpsk0 noise(crypto::NoiseNNpsk0::Role::responder, key_, session_prologue(*peer, id_));
    if (!noise.read_message(start.subspan(start.size() - NOISE_MESSAGE)))
        return std::nullopt;
    const auto message = noise.write_message();
    if (message.empty())
        return std::nullopt;
    keys_ = session_keys(noise);
    std::vector<std::uint8_t> out;
    header(out, MessageType::session_reply);
    out.insert(out.end(), message.begin(), message.end());
    return out;
}

} // namespace systems::leal::campello_net::pairing
