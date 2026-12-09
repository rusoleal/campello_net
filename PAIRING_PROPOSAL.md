# Pairing and session keys: proposal

**Status: agreed and built (0.6.0).** Asked for by campello_fui's network viewers (its `docs/VIEWERS.md`, D-050): the first time the app connects to a viewer, the viewer shows a 6-digit code and the person at the app types it in. From then on the two recognise each other and every session is encrypted, with no code.

## What campello_net has, and what's missing

- **Has:** ChaCha20-Poly1305, HMAC-SHA256 and SHA-256 (`crypto/`), and `EncryptedTransport`, which wraps any transport with one pre-shared 32-byte key.
- **No curve arithmetic.** A pairing code has about 20 bits. Hashing it into a key would let anyone who records one exchange try all million codes offline in under a second. Stopping that takes a PAKE (password-authenticated key exchange), and every practical PAKE needs elliptic curves.
- **No secure random source.** A key exchange needs fresh secrets from the OS.
- **`EncryptedTransport` can't safely reuse a stored key.** Its nonce counters start at 0 on each new transport. Two sessions under the same stored key would reuse nonces, which breaks ChaCha20-Poly1305 completely. So each session needs its own fresh key, derived from the stored one and new randomness from both sides.

## The design

Two exchanges, both standard, both on X25519:

1. **Pairing, once per app–viewer pair: CPace** (draft-irtf-cfrg-cpace, the balanced PAKE the CFRG chose in its 2020 PAKE selection). Each side maps the code, both ids and a session id onto a curve point (Elligator2, RFC 9380), then does a Diffie-Hellman exchange from it: one message each way. An eavesdropper learns nothing that lets them test codes offline, and an active attacker gets one guess per attempt. The resulting key is run through HKDF into a 32-byte **pairing key** that both sides store, under the other side's id.
2. **Every session, the first included: Noise `NNpsk0_25519_ChaChaPoly_SHA256`** (the Noise Protocol Framework, rev. 34), with the pairing key as the PSK. Both sides send fresh X25519 keys, and the session keys mix the DH result with the pairing key. This gives fresh keys per session (fixing the nonce problem) and forward secrecy: a pairing key stolen later doesn't decrypt recorded sessions. A side without the right pairing key fails on the first message, so a wrong code shows up there, at the viewer.

```
app (initiator)                               viewer (responder)
  ── Pair: CPace Ya, app id, nonce ──────────▶   (only when not paired yet)
  ◀────────────────── CPace Yb, viewer nonce ──
                pairing key = HKDF(CPace key, ids)
  ── Noise msg 1: psk, e (+ empty payload) ──▶   wrong key: rejected here
  ◀──────────────────── Noise msg 2: e, ee ───
       split() → app→viewer key, viewer→app key → EncryptedTransport
```

### Guessing

The viewer runs one pairing at a time. After 3 wrong attempts it shows a new code, and every failure adds a second's wait before the next attempt. A code expires 5 minutes after it's shown, and pairing is only open while the viewer is showing its code. An attacker on the LAN then has about a 3-in-a-million chance per code shown.

## API

Socket-free state machines, like `mdns_engine`: they take and return bytes. The caller sends those bytes over the inner transport, reliable and ordered, before it wraps that transport in `EncryptedTransport`.

```cpp
namespace systems::leal::campello_net::crypto {
/// OS randomness: arc4random_buf (Apple), getrandom (Linux, Android),
/// BCryptGenRandom (Windows), crypto.getRandomValues (Emscripten).
void random_bytes(std::span<std::uint8_t> out);
/// RFC 5869, over the HMAC-SHA256 we have.
void hkdf_sha256(salt, ikm, info, std::span<std::uint8_t> out);
}

namespace systems::leal::campello_net::pairing {
struct SessionKeys { std::array<std::uint8_t, 32> send, receive; };

class PairingInitiator {   // the app
public:
    PairingInitiator(std::string_view code, std::string_view my_id, std::string_view peer_id);
    std::vector<std::uint8_t> start();                       // → viewer
    std::optional<std::array<std::uint8_t, 32>> finish(std::span<const std::uint8_t> reply);
};
class PairingResponder;    // the viewer: reply(message) → bytes, and the pairing key

class SessionInitiator {   // Noise NNpsk0
public:
    explicit SessionInitiator(std::span<const std::uint8_t, 32> pairing_key);
    std::vector<std::uint8_t> start();
    std::optional<SessionKeys> finish(std::span<const std::uint8_t> reply);  // nothing: wrong key
};
class SessionResponder;    // reply(message) → bytes or nothing (wrong key), then keys()
}

// EncryptedTransport gains a constructor taking the two session keys
// directly, beside today's single-key one (which stays):
EncryptedTransport(std::unique_ptr<ITransport> inner, const pairing::SessionKeys& keys);
```

The responder's rate limits belong to the app (campello_fui's viewer), which also shows the code and stores the pairing keys: ideally in the platform's keychain, in a file of the viewer's own to begin with.

## The curve code: vendor Monocypher, don't write our own

X25519 and Elligator2 need constant-time field arithmetic. That's easy to get subtly wrong, in ways test vectors don't catch (timing leaks, edge-case carries). **[Monocypher](https://monocypher.org)** is a single C file with no dependencies, covering X25519, the Elligator2 map and SHA-512 (which CPace's X25519 suite uses). It was audited by Cure53 in 2020, is licensed BSD-2-Clause or CC0, and is used widely. Vendored in `src/crypto/third_party/`, only for curve arithmetic and SHA-512; our ChaCha20-Poly1305, HMAC and SHA-256 stay.

The alternative is our own ~600 lines of curve code: keeps campello_net's "nothing vendored" line, at the cost of crypto nobody has reviewed. Not recommended.

## Not affected

Chromecasts: the app talks to them over Cast's own TLS (Cast v2), and Cast has its own trust model. Pairing is between the app and our own viewers.

## Tests

- RFC 7748 (X25519) and RFC 5869 (HKDF) vectors.
- The CPace draft's X25519 test vectors.
- Noise's published `NNpsk0_25519_ChaChaPoly_SHA256` vectors (cacophony).
- End to end over `LoopbackTransport`: pair, then a session, then encrypted traffic both ways; a wrong code fails at the responder; a stored key from another viewer fails; a replayed message 1 from an old session gets no usable keys.

## As built

- **Messages.** Each starts with its type (1 pair start, 2 pair reply, 3 session start, 4 session reply) and a version byte (1).
  - Pair start: a 16-byte session id the initiator picks, its CPace share and its id.
  - Pair reply: the responder's share and its id.
  - Session start: the initiator's id, then Noise message 1.
  - Session reply: Noise message 2.
- **CPace inputs.** The code is CPace's password. The channel identifier is the fixed `campello_net pairing v1`. Each side's id is its associated data, so the ids are bound into the key.
- **Keys.** The pairing key is HKDF-SHA256 over CPace's 64-byte key, salted with the session id. The Noise prologue binds both ids, so a session start can't be replayed to another device or renamed.
- **No key confirmation inside pairing.** The first session confirms the key: a responder holding a key from a wrong code rejects Noise message 1. So both sides keep a pairing key only once a session with it succeeds.
- **A bug found on the way.** Noise's vectors exposed it: our ChaCha20-Poly1305 computed non-standard tags (a wrong Poly1305 clamp, and no final reduction). Fixed, and now cross-checked against Monocypher.

## Release

campello_net 0.6.0, after green CI: `random_bytes`, HKDF, the vendored curve code, `pairing::`, the new `EncryptedTransport` constructor.
