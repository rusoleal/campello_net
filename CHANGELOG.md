# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.7.1] - 2026-12-12

### Fixed
- **`UdpTransport`: a client whose handshake was lost stayed connecting for ever.** `connect()` sent the handshake once; if that packet was dropped (Wi-Fi), `is_connected()` never turned true and nothing said so. A connecting client now sends it again every 250 ms until the server answers (dropped like any silent connection after 5 s). campello_fui's `campello_fui_cli play` hung this way, printing nothing.
- **Connected transports bounced handshakes back and forth for as long as they were connected.** Each side answered every handshake, the other side's answers included. Now only a server answers (each handshake, so a client's resends are answered too); a client answers none. A 0.7.0 client with a 0.7.1 server still bounces them until the client is upgraded.

## [0.7.0] - 2026-12-09

### Added
- **Android's Wi-Fi multicast lock.** Many phones drop incoming multicast on Wi-Fi unless an app holds a `WifiManager.MulticastLock`, so service discovery found nothing there. `campello_net::android::set_java_vm(vm, context)` (`campello_net/android/java_vm.hpp`) gives campello_net the Java VM, and it holds the lock while any `ServiceAdvertiser` or `ServiceBrowser` runs, letting it go when the last stops. `context` is optional: without it, the app's `Application` is used. The app needs the `CHANGE_WIFI_MULTICAST_STATE` permission; without it, or without the VM, discovery goes on as before. `multicast_lock_held()` says whether it's held.
- Android builds link `liblog`, for a line in logcat when the lock is taken, refused or let go.

### Fixed
- **On Android every device announced itself as `localhost.local.`**, the name `gethostname()` gives there, so two of them clashed (and were renamed `localhost-2`). Where the system's host name is `localhost` or empty, the engine now uses `campello-` and 6 random hex digits.

## [0.6.1] - 2026-12-09

### Fixed
- **`UdpTransport`: reliable messages larger than one packet never arrived.** A message over `MAX_PAYLOAD_SIZE` (1184 bytes) went as fragments that all shared one sequence number, so on a reliable channel the receiver kept the first fragment and dropped the rest as old. The message never completed, and later messages overtook it. Now every fragment is a packet with its own sequence; ordered channels put a message's fragments back together in order, and unordered and unreliable ones by the first fragment's sequence.
- **Reliable packets that arrived ahead of a gap were buffered but never delivered.** They now wait (up to 1024 packets ahead) and go out, in order, when the gap fills. Unordered channels deliver at once and drop repeats.
- **Fragment tracking used an 8-bit mask**, so messages of more than 8 fragments (or 32 by the type's intent) were undefined. Any number up to the 255-fragment limit works: about 300 KB.
- **Acks for the reliable channels only rode on data going the other way**, as the keepalive carried channel 0's. A channel with something to acknowledge now sends an ack packet each `poll()`. Acks are cumulative (everything up to `ack` arrived) with a bit for each of the 32 packets after.
- **A connection dropped after 10 retries of one packet**, half a second on a fast link with a little loss. It now drops after a packet goes unacknowledged for 10 seconds. Retransmissions no longer feed the round-trip estimate.
- A reliable channel keeps at most 256 packets unacknowledged; more wait their turn, instead of all going out at once.

### Changed
- **The packet header's protocol id is now `0xCA18`** (was `0xCA17`): the sequencing above changed what's on the wire, so 0.6.0 and older peers ignore 0.6.1's packets instead of misreading them. Upgrade both ends together.

### Added
- Tests: large and small messages, interleaved, on reliable ordered and unordered channels, directly and through a relay that drops, delays and repeats packets.

## [0.6.0] - 2026-12-09

### Added
- **Pairing and encrypted sessions** (`pairing.hpp`, `PAIRING_PROPOSAL.md`). Two devices pair once with a short code: one shows it (`pairing::random_code()`), the other is given it.
  - Pairing: `PairingInitiator` and `PairingResponder` run CPace with X25519 and SHA-512 (draft-irtf-cfrg-cpace-16), one message each way. Both get the same pairing key only if the codes matched, and an eavesdropper can't test codes offline. Each side's id travels in the clear and is bound into the key.
  - Sessions: `SessionInitiator` and `SessionResponder` run Noise `NNpsk0_25519_ChaChaPoly_SHA256` with the pairing key, one message each way. Fresh keys every connection, with forward secrecy. A wrong key, so a wrong code at pairing, fails at the responder. The session start names the initiator, so the responder can look its key up.
  - Socket-free: each side makes and reads bytes, which the caller sends over its transport, then wraps that transport in `EncryptedTransport`.
- `EncryptedTransport(inner, client_to_server, server_to_client)`: a key for each direction, as a key exchange gives them.
- `crypto::random_bytes()` (the OS's secure random source), `crypto::hkdf_sha256()` (RFC 5869), `crypto::x25519()`, `crypto::elligator2_curve25519()`, `crypto::sha512()`, `crypto::cpace::`, `crypto::NoiseNNpsk0`.
- **Monocypher 4.0.2, vendored** (`src/crypto/third_party/monocypher/`, BSD-2-Clause or CC0) for X25519, Elligator2 and SHA-512 only. The project now enables C as well as C++. Windows also links `bcrypt`.
- Tests: `test_pairing.cpp`, with the RFC 5869 and RFC 7748 vectors, the CPace draft's X25519 vectors (low-order points included), Noise's `NNpsk0` vector from cacophony (handshake and transport messages), and pairing end to end over `LoopbackTransport`. `test_crypto.cpp` cross-checks ChaCha20-Poly1305 against Monocypher's on 64 random keys and lengths.

### Fixed
- **ChaCha20-Poly1305 computed wrong tags for most keys.** Poly1305 cleared one low bit of r's bytes 4, 8 and 12 instead of two, and its final step skipped the full carry and the reduction mod 2^130 - 5. The RFC 8439 vector in the tests used a key that hid both. `EncryptedTransport` worked between two campello_net peers, as both computed the same wrong tags, but **encrypted traffic doesn't interoperate with 0.5.0 or older**: upgrade both ends together.

## [0.5.0] - 2026-12-09

### Added
- **Our own mDNS engine** for service discovery on Windows, Android and Linux (`SERVICE_DISCOVERY_PROPOSAL.md`): `ServiceAdvertiser` and `ServiceBrowser` work there now, through `discovery::mdns::Advertiser` and `Browser`. It probes and renames on conflict (instance "Name (2)", host "host-2", simultaneous probes tie-broken), announces, answers with the receiving interface's addresses (known answers left out, one-shot resolvers answered by unicast), says goodbye; browses with backoff and known answers, resolves, caches with cache-flush, refreshes, and loses a service on goodbye or expiry. One socket per address family on port 5353, shared with the system's responder, the interface of each packet from `IP_PKTINFO` (`WSARecvMsg` on Windows). Also built on Apple platforms, where tests run it against mDNSResponder. Windows links `ws2_32` and `iphlpapi`.
- `discovery::mdns`: the message codec (`mdns_message.hpp`), the socket-free engine (`mdns_engine.hpp`), sockets and interfaces (`mdns_socket.hpp`).
- Tests: `test_mdns_message.cpp`, `test_mdns_engine.cpp` (a fake network and clock), `test_mdns_service.cpp` (real sockets on Windows and Linux CI; on macOS also against mDNSResponder, where they stop with a warning if the process has no local network access, as on CI runners).

### Changed
- Windows uses the engine, not the system's `windns.h` as first proposed: no renaming on conflict there, host and addresses passed in by hand, and fragile cancellation.

### Known issues
- Android: no Wi-Fi multicast lock yet, so phones that filter multicast miss queries and announcements.

## [0.4.0] - 2026-12-09

### Added
- **DNS-SD service discovery** (`discovery::ServiceAdvertiser`, `discovery::ServiceBrowser`; `SERVICE_DISCOVERY_PROPOSAL.md`): publish a service over multicast DNS with a TXT record, and browse for a type, with services reported once resolved (host, port, TXT, addresses) and found, updated and lost callbacks inside `poll()`. On macOS and iOS through the system's dns_sd, with every query on one daemon connection; addresses are looked up on every interface. Windows and Android / Linux are next; there `start()` fails and says so. Link-local IPv6 addresses are left out until `Address` carries an interface. Also `is_valid_service_type()`, `encode_txt()` and `decode_txt()`. Tests: `tests/test_service_discovery.cpp` (an advertiser and a browser in one process: found, TXT updated, lost; stopping from a callback).

## [0.3.0] - 2026-12-05

### Added
- **`transport::UdpSocket`**: a plain UDP socket, datagrams in and out as they are, for protocols other programs speak (OSC, Art-Net, sACN) where `UdpTransport`'s packet header doesn't belong. Dual-stack (IPv6 taking IPv4-mapped addresses, IPv4 only where IPv6 is missing), non-blocking, with `receive_from()` waiting up to a timeout (`poll` / `WSAPoll`) so a listener thread can block on it. Options for `SO_REUSEADDR` (with `SO_REUSEPORT` where it exists) and `SO_BROADCAST`; `local_address()` reports a port the system picked. WinSock2 and BSD sockets; not built for Emscripten. Tests: `tests/test_udp_socket.cpp`.

### Fixed
- `LanDiscovery advertiser can update player count` (test) no longer fails when a beacon sent before the count changed arrives after it: it waits for a beacon with the new count.

## [0.2.0] - 2026-04-27

### Added
- **WebAssembly / Emscripten support**: `EmscriptenWebSocketTransport` wraps the browser's native `WebSocket` API for client-only WASM builds.
- **WASM example**: `examples/wasm_client/` with HTML/JS interop and a Python dev server.
- **CI**: GitHub Actions Emscripten build job (`build-wasm`).

### Changed
- **Transport refactoring**: Extracted `address.cpp` and `packet.cpp` from `udp_transport.cpp` for cleaner platform-specific separation.
- **Build system**: CMake now conditionally compiles `udp_transport.cpp` / `lan_discovery.cpp` on native platforms and `emscripten_websocket_transport.cpp` on Emscripten; LAN discovery is excluded from WASM builds.

## [0.1.0] - 2026-04-23

### Added
- Initial release of `campello_net` — a C++20 multiplatform multiplayer networking library.
- **Transport layer**: UDP transport (WinSock2 / BSD sockets), loopback transport, encrypted transport (ChaCha20-Poly1305), and network simulator with configurable latency, jitter, packet loss, and duplication.
- **Serialization**: `BitStream` with bit-packing, varints, half-floats, quaternion smallest-three compression, and delta encoding.
- **Connection management**: Server / Client / Host modes, connection approval, graceful disconnect, timeout detection, and keep-alive heartbeats.
- **Entity replication**: `NetworkEntityManager` with server-authoritative spawn/despawn, ownership, late-joiner catch-up, and prefab registry.
- **Component replication**: `NetworkReplicationManager` with delta compression, snapshot history (128-entry ring buffer), per-client baselines, and full-sync fallback.
- **Interest management**: `InterestFilter` callbacks, per-client visibility tracking, and `SpatialInterestManager` with grid-based spatial partitioning and configurable relevancy radius.
- **RPCs**: Type-safe `RpcManager` with variadic `invoke_client` / `invoke_server` / `invoke_broadcast`, `RpcParams` (sender, timestamp, RTT), authority checks, and per-RPC rate limiting.
- **Prediction & interpolation**: `InputBuffer` (256-tick ring buffer), lag compensation with rewind-tick history, snapshot interpolation with `ClientSnapshotBuffer`, and extrapolation hooks.
- **Clock sync**: `NetworkTime` with NTP-style exchange, `NetworkClock` discrete tick counter, and tick alignment.
- **Security**: HMAC-SHA256 connection tokens, per-client token-bucket rate limiting (messages/sec, bytes/sec, RPCs/sec), max packet size enforcement, and replay-protected encrypted transport.
- **Discovery**: UDP broadcast LAN beacon discovery (`LanDiscovery`) with live player count updates.
- **Multi-transport**: `set_transport()` / `add_transport()` with cross-transport routing and per-client transport tracking.
- **Stats & logging**: `NetStats` per connection (bandwidth EMA, RTT, packet loss), compile-time log levels, and runtime log callbacks.
- **Examples**: echo, chat, cubes (replicated entities with spatial culling), pong (2-player with interpolation), and stress_test (benchmark tool).
- **Tests**: 155 test cases with 1,889 assertions covering transport, serialization, replication, RPCs, crypto, clock sync, memory auditing, and network simulation.

[0.2.0]: https://github.com/rusoleal/campello_net/releases/tag/v0.2.0
[0.1.0]: https://github.com/rusoleal/campello_net/releases/tag/v0.1.0
