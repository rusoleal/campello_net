# Monocypher 4.0.2, vendored

From the official release tarball, https://monocypher.org/download/monocypher-4.0.2.tar.gz
(SHA-512 `bf275d4c53ff94af6cdc723a4e002e9f080f4d1436c86c76bb37870b34807f1d7b32331d8ff8a1aeb369e946f3769021e03e63efac25b82efc5abf54dc084714`),
unmodified: `src/monocypher.{c,h}` and `src/optional/monocypher-ed25519.{c,h}`. Licence: BSD-2-Clause or CC0 (LICENCE.md).

campello_net uses it only for X25519, the Elligator2 map and SHA-512 (`src/crypto/curve25519.cpp`); its own ChaCha20-Poly1305, HMAC and SHA-256 stay. To update: replace these four files from a new release tarball, check its published SHA-512, and run the crypto tests.
