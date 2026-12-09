#include "campello_net/crypto/cpace.hpp"

#include <algorithm>

namespace systems::leal::campello_net::crypto::cpace {

namespace {

constexpr std::uint8_t DSI[] = {'C', 'P', 'a', 'c', 'e', '2', '5', '5'};
constexpr std::uint8_t DSI_ISK[] = {'C', 'P', 'a', 'c', 'e', '2', '5', '5', '_', 'I', 'S', 'K'};
constexpr std::size_t SHA512_BLOCK = 128;

std::size_t lv_size(std::size_t n) noexcept {
    std::size_t size = 1;
    while (n >= 128) {
        n >>= 7;
        ++size;
    }
    return size;
}

} // namespace

void append_lv(std::vector<std::uint8_t>& out, std::span<const std::uint8_t> bytes) {
    std::size_t n = bytes.size();
    while (true) {
        if (n < 128) {
            out.push_back(static_cast<std::uint8_t>(n));
            break;
        }
        out.push_back(static_cast<std::uint8_t>((n & 0x7f) | 0x80));
        n >>= 7;
    }
    out.insert(out.end(), bytes.begin(), bytes.end());
}

std::vector<std::uint8_t> generator_string(std::span<const std::uint8_t> prs, std::span<const std::uint8_t> ci,
                                           std::span<const std::uint8_t> sid) {
    const std::size_t used = lv_size(prs.size()) + prs.size() + lv_size(sizeof(DSI)) + sizeof(DSI) + 1;
    const std::size_t zpad = SHA512_BLOCK > used ? SHA512_BLOCK - used : 0;
    std::vector<std::uint8_t> out;
    append_lv(out, DSI);
    append_lv(out, prs);
    const std::vector<std::uint8_t> zeros(zpad, 0);
    append_lv(out, zeros);
    append_lv(out, ci);
    append_lv(out, sid);
    return out;
}

Bytes32 calculate_generator(std::span<const std::uint8_t> prs, std::span<const std::uint8_t> ci,
                            std::span<const std::uint8_t> sid) noexcept {
    std::vector<std::uint8_t> gen = generator_string(prs, ci, sid);
    std::array<std::uint8_t, 64> hash = sha512(gen);
    // H.hash(gen_str, 32), then decodeUCoordinate (bit 255 is cleared by the map).
    Bytes32 u;
    std::copy_n(hash.begin(), 32, u.begin());
    const Bytes32 g = elligator2_curve25519(u);
    wipe(gen);
    wipe(hash);
    wipe(u);
    return g;
}

std::array<std::uint8_t, 64> isk(std::span<const std::uint8_t> sid, std::span<const std::uint8_t, 32> k,
                                 std::span<const std::uint8_t, 32> ya, std::span<const std::uint8_t> ada,
                                 std::span<const std::uint8_t, 32> yb, std::span<const std::uint8_t> adb) {
    std::vector<std::uint8_t> m;
    append_lv(m, DSI_ISK);
    append_lv(m, sid);
    append_lv(m, k);
    append_lv(m, ya);
    append_lv(m, ada);
    append_lv(m, yb);
    append_lv(m, adb);
    const std::array<std::uint8_t, 64> out = sha512(m);
    wipe(m);
    return out;
}

} // namespace systems::leal::campello_net::crypto::cpace
