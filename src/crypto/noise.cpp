#include "campello_net/crypto/noise.hpp"

#include "campello_net/crypto/chachapoly.hpp"
#include "campello_net/crypto/hmac_sha256.hpp"
#include "campello_net/crypto/random.hpp"

#include <algorithm>
#include <cstring>

namespace systems::leal::campello_net::crypto {

namespace {

constexpr char PROTOCOL_NAME[] = "Noise_NNpsk0_25519_ChaChaPoly_SHA256";
constexpr std::size_t TAG = ChaCha20Poly1305::TAG_SIZE;

Bytes32 hmac(std::span<const std::uint8_t> key, std::span<const std::uint8_t> data) noexcept {
    Bytes32 out;
    hmac_sha256(key.data(), key.size(), data.data(), data.size(), out.data());
    return out;
}

/// Noise's HKDF(chaining_key, ikm): two or three 32-byte outputs.
void noise_hkdf(const Bytes32& ck, std::span<const std::uint8_t> ikm, Bytes32& o1, Bytes32& o2,
                Bytes32* o3 = nullptr) noexcept {
    Bytes32 temp = hmac(ck, ikm);
    const std::uint8_t one = 1;
    o1 = hmac(temp, {&one, 1});
    std::uint8_t buffer[33];
    std::memcpy(buffer, o1.data(), 32);
    buffer[32] = 2;
    o2 = hmac(temp, buffer);
    if (o3 != nullptr) {
        std::memcpy(buffer, o2.data(), 32);
        buffer[32] = 3;
        *o3 = hmac(temp, buffer);
    }
    wipe(temp);
    wipe(buffer);
}

void nonce_for(std::uint64_t n, std::uint8_t nonce[12]) noexcept {
    std::memset(nonce, 0, 12);
    for (int i = 0; i < 8; ++i)
        nonce[4 + i] = static_cast<std::uint8_t>(n >> (8 * i));
}

} // namespace

NoiseNNpsk0::NoiseNNpsk0(Role role, std::span<const std::uint8_t, 32> psk, std::span<const std::uint8_t> prologue)
    : role_(role) {
    // The name is longer than 32 bytes: h = HASH(name).
    sha256(reinterpret_cast<const std::uint8_t*>(PROTOCOL_NAME), sizeof(PROTOCOL_NAME) - 1, h_.data());
    ck_ = h_;
    mix_hash(prologue);
    std::copy(psk.begin(), psk.end(), psk_.begin());
    random_bytes(e_);
    e_pub_ = x25519_public_key(e_);
}

NoiseNNpsk0::~NoiseNNpsk0() {
    wipe(ck_);
    wipe(k_);
    wipe(e_);
    wipe(psk_);
}

void NoiseNNpsk0::set_ephemeral(std::span<const std::uint8_t, 32> private_key) noexcept {
    std::copy(private_key.begin(), private_key.end(), e_.begin());
    e_pub_ = x25519_public_key(e_);
}

void NoiseNNpsk0::mix_hash(std::span<const std::uint8_t> data) noexcept {
    std::vector<std::uint8_t> buffer(h_.begin(), h_.end());
    buffer.insert(buffer.end(), data.begin(), data.end());
    sha256(buffer.data(), buffer.size(), h_.data());
}

void NoiseNNpsk0::mix_key(std::span<const std::uint8_t> ikm) noexcept {
    noise_hkdf(ck_, ikm, ck_, k_);
    has_k_ = true;
    n_ = 0;
}

void NoiseNNpsk0::mix_key_and_hash(std::span<const std::uint8_t> ikm) noexcept {
    Bytes32 temp_h;
    noise_hkdf(ck_, ikm, ck_, temp_h, &k_);
    mix_hash(temp_h);
    has_k_ = true;
    n_ = 0;
}

void NoiseNNpsk0::encrypt_and_hash(std::span<const std::uint8_t> plaintext, std::vector<std::uint8_t>& out) {
    // Every token here sets a key before a payload is written.
    std::uint8_t nonce[12];
    nonce_for(n_++, nonce);
    const std::size_t at = out.size();
    out.resize(at + plaintext.size() + TAG);
    ChaCha20Poly1305::seal(k_.data(), nonce, h_.data(), h_.size(), plaintext.data(), plaintext.size(), out.data() + at,
                           plaintext.size() + TAG);
    mix_hash({out.data() + at, plaintext.size() + TAG});
}

bool NoiseNNpsk0::decrypt_and_hash(std::span<const std::uint8_t> ciphertext, std::vector<std::uint8_t>& out) {
    if (ciphertext.size() < TAG)
        return false;
    std::uint8_t nonce[12];
    nonce_for(n_++, nonce);
    out.resize(ciphertext.size() - TAG + 1); // never zero-sized
    if (!ChaCha20Poly1305::open(k_.data(), nonce, h_.data(), h_.size(), ciphertext.data(), ciphertext.size(),
                                out.data(), out.size())) {
        return false;
    }
    out.resize(ciphertext.size() - TAG);
    mix_hash(ciphertext);
    return true;
}

std::vector<std::uint8_t> NoiseNNpsk0::write_message(std::span<const std::uint8_t> payload) {
    std::vector<std::uint8_t> out;
    if (failed_)
        return out;
    if (role_ == Role::initiator && step_ == 0) {
        // -> psk, e
        mix_key_and_hash(psk_);
        out.insert(out.end(), e_pub_.begin(), e_pub_.end());
        mix_hash(e_pub_);
        mix_key(e_pub_);
    } else if (role_ == Role::responder && step_ == 1) {
        // <- e, ee
        out.insert(out.end(), e_pub_.begin(), e_pub_.end());
        mix_hash(e_pub_);
        mix_key(e_pub_);
        Bytes32 dh = x25519(e_, re_);
        if (is_zero(dh)) {
            failed_ = true;
            return {};
        }
        mix_key(dh);
        wipe(dh);
    } else {
        return out;
    }
    encrypt_and_hash(payload, out);
    ++step_;
    return out;
}

std::optional<std::vector<std::uint8_t>> NoiseNNpsk0::read_message(std::span<const std::uint8_t> message) {
    const bool turn = (role_ == Role::responder && step_ == 0) || (role_ == Role::initiator && step_ == 1);
    if (failed_ || !turn || message.size() < 32 + TAG) {
        failed_ = true;
        return std::nullopt;
    }
    std::copy_n(message.begin(), 32, re_.begin());
    if (role_ == Role::responder) {
        // -> psk, e
        mix_key_and_hash(psk_);
        mix_hash(re_);
        mix_key(re_);
    } else {
        // <- e, ee
        mix_hash(re_);
        mix_key(re_);
        Bytes32 dh = x25519(e_, re_);
        if (is_zero(dh)) {
            failed_ = true;
            return std::nullopt;
        }
        mix_key(dh);
        wipe(dh);
    }
    std::vector<std::uint8_t> payload;
    if (!decrypt_and_hash(message.subspan(32), payload)) {
        failed_ = true;
        return std::nullopt;
    }
    ++step_;
    return payload;
}

std::pair<Bytes32, Bytes32> NoiseNNpsk0::split() const noexcept {
    std::pair<Bytes32, Bytes32> keys;
    noise_hkdf(ck_, {}, keys.first, keys.second);
    return keys;
}

} // namespace systems::leal::campello_net::crypto
