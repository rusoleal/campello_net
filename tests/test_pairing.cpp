#include <array>
#include <campello_net/crypto/chachapoly.hpp>
#include <campello_net/crypto/cpace.hpp>
#include <campello_net/crypto/curve25519.hpp>
#include <campello_net/crypto/hmac_sha256.hpp>
#include <campello_net/crypto/noise.hpp>
#include <campello_net/crypto/random.hpp>
#include <campello_net/pairing.hpp>
#include <campello_net/transport/encrypted_transport.hpp>
#include <campello_net/transport/loopback_transport.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using namespace systems::leal::campello_net;
using crypto::Bytes32;

namespace {

std::vector<std::uint8_t> hex(std::string_view text) {
    std::vector<std::uint8_t> out;
    auto nibble = [](char c) {
        return static_cast<std::uint8_t>(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    };
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>((nibble(text[i]) << 4) | nibble(text[i + 1])));
    }
    return out;
}

Bytes32 hex32(std::string_view text) {
    const auto v = hex(text);
    REQUIRE(v.size() == 32);
    Bytes32 out;
    std::copy(v.begin(), v.end(), out.begin());
    return out;
}

template <typename T> std::vector<std::uint8_t> vec(const T& bytes) {
    return std::vector<std::uint8_t>(bytes.begin(), bytes.end());
}

std::vector<std::uint8_t> text(std::string_view s) {
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

} // namespace

// ── Primitives against published vectors ────────────────────────────────────

TEST_CASE("HKDF-SHA256 RFC 5869 vectors", "[crypto][pairing]") {
    std::vector<std::uint8_t> okm(42);
    const std::vector<std::uint8_t> ikm(22, 0x0b);
    crypto::hkdf_sha256(hex("000102030405060708090a0b0c"), ikm, hex("f0f1f2f3f4f5f6f7f8f9"), okm);
    CHECK(okm == hex("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865"));
    crypto::hkdf_sha256({}, ikm, {}, okm); // test case 3: no salt, no info
    CHECK(okm == hex("8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8"));
}

TEST_CASE("X25519 RFC 7748 vectors", "[crypto][pairing]") {
    CHECK(crypto::x25519(hex32("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4"),
                         hex32("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c")) ==
          hex32("c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"));
    const Bytes32 alice = hex32("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    const Bytes32 bob = hex32("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    CHECK(crypto::x25519_public_key(alice) ==
          hex32("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"));
    CHECK(crypto::x25519_public_key(bob) == hex32("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"));
    const Bytes32 shared = hex32("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
    CHECK(crypto::x25519(alice, crypto::x25519_public_key(bob)) == shared);
    CHECK(crypto::x25519(bob, crypto::x25519_public_key(alice)) == shared);
}

TEST_CASE("CPace X25519 SHA-512 vectors (draft-irtf-cfrg-cpace-16, B.1)", "[crypto][pairing]") {
    const auto prs = text("Password");
    const auto ci = hex("6f630b425f726573706f6e6465720b415f696e69746961746f72");
    const auto sid = hex("7e4b4791d6a8ef019b936c79fb7f2c57");

    CHECK(crypto::cpace::generator_string(prs, ci, sid) ==
          hex("0843506163653235350850617373776f72646d000000000000000000"
              "00000000000000000000000000000000000000000000000000000000"
              "00000000000000000000000000000000000000000000000000000000"
              "00000000000000000000000000000000000000000000000000000000"
              "000000000000000000000000000000001a6f630b425f726573706f6e"
              "6465720b415f696e69746961746f72107e4b4791d6a8ef019b936c79"
              "fb7f2c57"));
    const Bytes32 g = crypto::cpace::calculate_generator(prs, ci, sid);
    CHECK(g == hex32("64e8099e3ea682cfdc5cb665c057ebb514d06bf23ebc9f743b51b82242327074"));

    const Bytes32 ya = hex32("21b4f4bd9e64ed355c3eb676a28ebedaf6d8f17bdc365995b319097153044080");
    const Bytes32 yb = hex32("848b0779ff415f0af4ea14df9dd1d3c29ac41d836c7808896c4eba19c51ac40a");
    const Bytes32 Ya = crypto::x25519(ya, g);
    const Bytes32 Yb = crypto::x25519(yb, g);
    CHECK(Ya == hex32("1b02dad6dbd29a07b6d28c9e04cb2f184f0734350e32bb7e62ff9dbcfdb63d15"));
    CHECK(Yb == hex32("20cda5955f82c4931545bcbf40758ce1010d7db4db2a907013d79c7a8fcf957f"));
    const Bytes32 K = hex32("f97fdfcfff1c983ed6283856a401de3191ca919902b323c5f950c9703df7297a");
    CHECK(crypto::x25519(ya, Yb) == K);
    CHECK(crypto::x25519(yb, Ya) == K);

    CHECK(vec(crypto::cpace::isk(sid, K, Ya, text("ADa"), Yb, text("ADb"))) ==
          hex("a051ee5ee2499d16da3f69f430218b8ea94a18a45b67f9e86495b382"
              "c33d14a5c38cecc0cc834f960e39e0d1bf7d76b9ef5d54eecc5e0f38"
              "6c97ad12da8c3d5f"));
}

TEST_CASE("CPace X25519 low-order points give the neutral element", "[crypto][pairing]") {
    const Bytes32 s = hex32("af46e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449aff");
    const char* const zero = "0000000000000000000000000000000000000000000000000000000000000000";
    const std::pair<const char*, const char*> cases[] = {
        {"0000000000000000000000000000000000000000000000000000000000000000", zero},
        {"0100000000000000000000000000000000000000000000000000000000000000", zero},
        {"ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", zero},
        {"e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800", zero},
        {"5f9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f1157", zero},
        {"edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", zero},
        {"daffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
         "d8e2c776bbacd510d09fd9278b7edcd25fc5ae9adfba3b6e040e8d3b71b21806"},
        {"eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", zero},
        {"dbffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
         "c85c655ebe8be44ba9c0ffde69f2fe10194458d137f09bbff725ce58803cdb38"},
        {"d9ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
         "db64dafa9b8fdd136914e61461935fe92aa372cb056314e1231bc4ec12417456"},
        {"cdeb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b880",
         "e062dcd5376d58297be2618c7498f55baa07d7e03184e8aada20bca28888bf7a"},
        {"4c9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f11d7",
         "993c6ad11c4c29da9a56f7691fd0ff8d732e49de6250b6c2e80003ff4629a175"},
    };
    for (const auto& [u, q] : cases) {
        INFO(u);
        CHECK(crypto::x25519(s, hex32(u)) == hex32(q));
    }
}

TEST_CASE("Elligator2 reduces inputs at and above 2^254 the same way", "[crypto][pairing]") {
    // r and p - r map to the same point; so do r and r + p (bit 255 ignored).
    Bytes32 r = hex32("0300000000000000000000000000000000000000000000000000000000000000");
    Bytes32 p_minus_r = hex32("eaffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f");
    Bytes32 r_plus_p = hex32("f0ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f");
    CHECK(crypto::elligator2_curve25519(r) == crypto::elligator2_curve25519(p_minus_r));
    CHECK(crypto::elligator2_curve25519(r) == crypto::elligator2_curve25519(r_plus_p));
    Bytes32 high = r;
    high[31] |= 0x80;
    CHECK(crypto::elligator2_curve25519(r) == crypto::elligator2_curve25519(high));
}

TEST_CASE("Noise NNpsk0 vector (cacophony)", "[crypto][pairing]") {
    const auto prologue = hex("4a6f686e2047616c74");
    const Bytes32 psk = hex32("54686973206973206d7920417573747269616e20706572737065637469766521");
    crypto::NoiseNNpsk0 init(crypto::NoiseNNpsk0::Role::initiator, psk, prologue);
    crypto::NoiseNNpsk0 resp(crypto::NoiseNNpsk0::Role::responder, psk, prologue);
    init.set_ephemeral(hex32("893e28b9dc6ca8d611ab664754b8ceb7bac5117349a4439a6b0569da977c464a"));
    resp.set_ephemeral(hex32("bbdb4cdbd309f1a1f2e1456967fe288cadd6f712d65dc7b7793d5e63da6b375b"));

    const auto m1 = init.write_message(hex("4c756477696720766f6e204d69736573"));
    CHECK(m1 == hex("ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c794479b962b8aff8485742ac32f905ba45369e"
                    "2465fb59e138a93d67a0d1266b6a54"));
    const auto p1 = resp.read_message(m1);
    REQUIRE(p1);
    CHECK(*p1 == hex("4c756477696720766f6e204d69736573"));
    const auto m2 = resp.write_message(hex("4d757272617920526f746862617264"));
    CHECK(m2 == hex("95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f144808843d6062704d5a9c422a8e834423f8c1fea"
                    "da7e8d0d910a1a2cd030fb584221e3"));
    REQUIRE(init.read_message(m2));
    REQUIRE(init.complete());
    REQUIRE(resp.complete());
    CHECK(init.handshake_hash() == hex32("f4d03dc34495c95729ea6de9e1b59004b59733102488b3e24bc441e0be208eaf"));
    CHECK(resp.handshake_hash() == init.handshake_hash());

    // Transport messages: initiator and responder take turns, each direction
    // with its own key and counter; Noise's nonce is 4 zero bytes and the
    // counter, little-endian.
    const auto [i2r, r2i] = init.split();
    CHECK(resp.split() == init.split());
    struct Transport {
        bool from_initiator;
        const char* payload;
        const char* ciphertext;
    };
    const Transport transport[] = {
        {true, "462e20412e20486179656b", "e632c3763d7669067383433197a3baddf146e9e70ad4b4e9e59e0f"},
        {false, "4361726c204d656e676572", "64c6bee32ea91c8474bb4c21d7a700109ad45af77b29764ba5eb1e"},
        {true, "4a65616e2d426170746973746520536179",
         "e2fa0bed0603b62d3ccac2ecabbf3fe33f3e86514909b323361626266cb2471cc8"},
        {false, "457567656e2042f6686d20766f6e2042617765726b",
         "0c01dc9cec1fe4ddd692e8dd32188aa351088dc91183639a53b57aa4692b5ebdef8b8ca111"},
    };
    std::uint64_t counters[2] = {0, 0};
    for (const Transport& t : transport) {
        const auto payload = hex(t.payload);
        std::uint8_t nonce[12] = {};
        const std::uint64_t n = counters[t.from_initiator ? 0 : 1]++;
        for (int i = 0; i < 8; ++i)
            nonce[4 + i] = static_cast<std::uint8_t>(n >> (8 * i));
        std::vector<std::uint8_t> out(payload.size() + 16);
        REQUIRE(crypto::ChaCha20Poly1305::seal(t.from_initiator ? i2r.data() : r2i.data(), nonce, nullptr, 0,
                                               payload.data(), payload.size(), out.data(), out.size()));
        CHECK(out == hex(t.ciphertext));
    }
}

TEST_CASE("Noise NNpsk0 fails on a different psk or prologue", "[crypto][pairing]") {
    const Bytes32 a{1};
    const Bytes32 b{2};
    const auto prologue = text("same");
    {
        crypto::NoiseNNpsk0 init(crypto::NoiseNNpsk0::Role::initiator, a, prologue);
        crypto::NoiseNNpsk0 resp(crypto::NoiseNNpsk0::Role::responder, b, prologue);
        CHECK_FALSE(resp.read_message(init.write_message()));
        CHECK(resp.failed());
        CHECK(resp.write_message().empty());
    }
    {
        crypto::NoiseNNpsk0 init(crypto::NoiseNNpsk0::Role::initiator, a, prologue);
        crypto::NoiseNNpsk0 resp(crypto::NoiseNNpsk0::Role::responder, a, text("other"));
        CHECK_FALSE(resp.read_message(init.write_message()));
    }
}

TEST_CASE("random_bytes fills, and differs between calls", "[crypto][pairing]") {
    std::array<std::uint8_t, 64> a{};
    std::array<std::uint8_t, 64> b{};
    crypto::random_bytes(a);
    crypto::random_bytes(b);
    CHECK_FALSE(crypto::is_zero(a));
    CHECK(a != b);
}

// ── Pairing ─────────────────────────────────────────────────────────────────

namespace {

struct Pair {
    std::optional<pairing::Paired> app;
    std::optional<pairing::Paired> viewer;
};

Pair pair(std::string_view app_code, std::string_view viewer_code) {
    pairing::PairingInitiator app(app_code, "app-1");
    pairing::PairingResponder viewer(viewer_code, "viewer-1");
    const auto start = app.start();
    REQUIRE(pairing::message_type(start) == pairing::MessageType::pair_start);
    const auto reply = viewer.reply(start);
    REQUIRE(reply);
    REQUIRE(pairing::message_type(*reply) == pairing::MessageType::pair_reply);
    return Pair{app.finish(*reply), viewer.result()};
}

/// A session from the app's key to a viewer holding `viewer_key`.
std::optional<std::pair<pairing::SessionKeys, pairing::SessionKeys>> session(const pairing::Key& app_key,
                                                                             const pairing::Key& viewer_key) {
    pairing::SessionInitiator app(app_key, "app-1", "viewer-1");
    const auto start = app.start();
    REQUIRE(pairing::SessionResponder::initiator_id(start) == "app-1");
    pairing::SessionResponder viewer(viewer_key, "viewer-1");
    const auto reply = viewer.reply(start);
    if (!reply)
        return std::nullopt;
    const auto keys = app.finish(*reply);
    REQUIRE(keys);
    REQUIRE(viewer.keys());
    return std::pair{*keys, *viewer.keys()};
}

} // namespace

TEST_CASE("Pairing with the same code gives both sides the same key", "[pairing]") {
    const auto [app, viewer] = pair("042917", "042917");
    REQUIRE(app);
    REQUIRE(viewer);
    CHECK(app->peer_id == "viewer-1");
    CHECK(viewer->peer_id == "app-1");
    CHECK(app->key == viewer->key);
    CHECK_FALSE(crypto::is_zero(app->key));

    const auto keys = session(app->key, viewer->key);
    REQUIRE(keys);
    CHECK(keys->first.initiator_to_responder == keys->second.initiator_to_responder);
    CHECK(keys->first.responder_to_initiator == keys->second.responder_to_initiator);
    CHECK(keys->first.initiator_to_responder != keys->first.responder_to_initiator);
}

TEST_CASE("A wrong code fails at the viewer, on the first session", "[pairing]") {
    const auto [app, viewer] = pair("042917", "042918");
    REQUIRE(app);
    REQUIRE(viewer);
    CHECK(app->key != viewer->key);
    CHECK_FALSE(session(app->key, viewer->key));
}

TEST_CASE("Every pairing and every session has new keys", "[pairing]") {
    const auto first = pair("123456", "123456");
    const auto second = pair("123456", "123456");
    CHECK(first.app->key != second.app->key);

    const auto a = session(first.app->key, first.viewer->key);
    const auto b = session(first.app->key, first.viewer->key);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->first.initiator_to_responder != b->first.initiator_to_responder);
}

TEST_CASE("A replayed session start gets keys the replayer can't know", "[pairing]") {
    const auto paired = pair("555000", "555000");
    pairing::SessionInitiator app(paired.app->key, "app-1", "viewer-1");
    const auto start = app.start();
    pairing::SessionResponder first(paired.viewer->key, "viewer-1");
    const auto reply = first.reply(start);
    REQUIRE(reply);
    REQUIRE(app.finish(*reply));
    // Someone recorded `start` and sends it again: the viewer answers with a
    // new ephemeral key, so the keys differ from the recorded session's, and
    // need the app's ephemeral private key, which the replayer lacks.
    pairing::SessionResponder again(paired.viewer->key, "viewer-1");
    REQUIRE(again.reply(start));
    CHECK(again.keys()->initiator_to_responder != first.keys()->initiator_to_responder);
}

TEST_CASE("Pairing refuses malformed and low-order messages", "[pairing]") {
    pairing::PairingInitiator app("111111", "app-1");
    auto start = app.start();
    {
        pairing::PairingResponder viewer("111111", "viewer-1");
        auto zero = start;
        std::fill(zero.begin() + 2 + 16, zero.begin() + 2 + 16 + 32, std::uint8_t{0}); // Ya = 0
        CHECK_FALSE(viewer.reply(zero));
        CHECK_FALSE(viewer.reply(std::vector<std::uint8_t>(start.begin(), start.end() - 1))); // short id
        auto version = start;
        version[1] = 9;
        CHECK_FALSE(viewer.reply(version));
        CHECK_FALSE(pairing::message_type(version));
    }
    pairing::PairingResponder viewer("111111", "viewer-1");
    auto reply = *viewer.reply(start);
    auto zero = reply;
    std::fill(zero.begin() + 2, zero.begin() + 2 + 32, std::uint8_t{0}); // Yb = 0
    CHECK_FALSE(app.finish(zero));
    CHECK_FALSE(pairing::PairingInitiator("111111", "").start().size()); // no id
}

TEST_CASE("A session start names the app; a mangled one gets no reply", "[pairing]") {
    const auto paired = pair("909090", "909090");
    pairing::SessionInitiator app(paired.app->key, "app-1", "viewer-1");
    auto start = app.start();
    CHECK(pairing::SessionResponder::initiator_id(start) == "app-1");
    // The id is bound to the handshake: renaming it breaks it.
    auto renamed = start;
    renamed[3] = 'b';
    pairing::SessionResponder viewer(paired.viewer->key, "viewer-1");
    CHECK_FALSE(viewer.reply(renamed));
    auto flipped = start;
    flipped.back() ^= 1;
    CHECK_FALSE(viewer.reply(flipped));
    // Talking to another viewer id fails too.
    pairing::SessionResponder other(paired.viewer->key, "viewer-2");
    CHECK_FALSE(other.reply(start));
}

TEST_CASE("Random codes are digits", "[pairing]") {
    for (int i = 0; i < 50; ++i) {
        const std::string code = pairing::random_code();
        REQUIRE(code.size() == 6);
        for (const char c : code)
            REQUIRE((c >= '0' && c <= '9'));
    }
    CHECK(pairing::random_code(8).size() == 8);
}

TEST_CASE("Pair, open a session and talk encrypted over a transport", "[pairing][transport]") {
    using namespace transport;
    auto hub = std::make_shared<LoopbackHub>();
    auto viewer_inner = std::make_unique<LoopbackTransport>(hub);
    auto app_inner = std::make_unique<LoopbackTransport>(hub);
    const Address viewer_addr("127.0.0.1", 23000);
    REQUIRE(viewer_inner->bind(viewer_addr));
    REQUIRE(app_inner->connect(viewer_addr));

    std::uint8_t buffer[512];
    std::size_t length = 0;
    Address from;
    auto app_send = [&](const std::vector<std::uint8_t>& m) {
        REQUIRE(app_inner->send(m.data(), m.size(), PacketReliability::ReliableOrdered));
        viewer_inner->poll();
        REQUIRE(viewer_inner->pop_receive(buffer, sizeof(buffer), length, from));
        return std::vector<std::uint8_t>(buffer, buffer + length);
    };
    auto viewer_send = [&](const std::vector<std::uint8_t>& m) {
        REQUIRE(viewer_inner->send_to(from, m.data(), m.size(), PacketReliability::ReliableOrdered));
        app_inner->poll();
        Address ignored;
        REQUIRE(app_inner->pop_receive(buffer, sizeof(buffer), length, ignored));
        return std::vector<std::uint8_t>(buffer, buffer + length);
    };

    const std::string code = pairing::random_code(); // shown on the viewer, typed into the app
    pairing::PairingInitiator pair_app(code, "app-1");
    pairing::PairingResponder pair_viewer(code, "viewer-1");
    const auto pair_reply = viewer_send(*pair_viewer.reply(app_send(pair_app.start())));
    const auto paired = pair_app.finish(pair_reply);
    REQUIRE(paired);

    pairing::SessionInitiator session_app(paired->key, "app-1", paired->peer_id);
    const auto session_start = app_send(session_app.start());
    REQUIRE(pairing::SessionResponder::initiator_id(session_start) == pair_viewer.result()->peer_id);
    pairing::SessionResponder session_viewer(pair_viewer.result()->key, "viewer-1");
    const auto keys = session_app.finish(viewer_send(*session_viewer.reply(session_start)));
    REQUIRE(keys);

    EncryptedTransport app(std::move(app_inner), keys->initiator_to_responder, keys->responder_to_initiator);
    EncryptedTransport viewer(std::move(viewer_inner), session_viewer.keys()->initiator_to_responder,
                              session_viewer.keys()->responder_to_initiator);
    const std::string hello = "{\"type\":\"hello\"}";
    REQUIRE(app.send(reinterpret_cast<const std::uint8_t*>(hello.data()), hello.size(),
                     PacketReliability::ReliableOrdered));
    viewer.poll();
    REQUIRE(viewer.pop_receive(buffer, sizeof(buffer), length, from));
    CHECK(std::string(reinterpret_cast<char*>(buffer), length) == hello);
    const std::string back = "{\"type\":\"hello\",\"name\":\"Stage left TV\"}";
    REQUIRE(viewer.send_to(from, reinterpret_cast<const std::uint8_t*>(back.data()), back.size(),
                           PacketReliability::ReliableOrdered));
    app.poll();
    Address ignored;
    REQUIRE(app.pop_receive(buffer, sizeof(buffer), length, ignored));
    CHECK(std::string(reinterpret_cast<char*>(buffer), length) == back);
}
