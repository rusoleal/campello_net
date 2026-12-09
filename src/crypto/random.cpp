#include "campello_net/crypto/random.hpp"

#include <cstdlib>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// After windows.h, which defines the types it uses.
#include <bcrypt.h>
#elif defined(__EMSCRIPTEN__)
#include <unistd.h>
#elif defined(__APPLE__) || defined(__ANDROID__)
#include <stdlib.h>
#else
#include <cerrno>
#include <sys/random.h>
#endif

namespace systems::leal::campello_net::crypto {

void random_bytes(std::span<std::uint8_t> out) noexcept {
    if (out.empty())
        return;
#if defined(_WIN32)
    if (BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        std::abort();
    }
#elif defined(__EMSCRIPTEN__)
    // getentropy gives at most 256 bytes a call.
    for (std::size_t done = 0; done < out.size(); done += 256) {
        const std::size_t n = out.size() - done < 256 ? out.size() - done : 256;
        if (getentropy(out.data() + done, n) != 0)
            std::abort();
    }
#elif defined(__APPLE__) || defined(__ANDROID__)
    arc4random_buf(out.data(), out.size());
#else
    std::size_t done = 0;
    while (done < out.size()) {
        const ssize_t n = getrandom(out.data() + done, out.size() - done, 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            std::abort();
        }
        done += static_cast<std::size_t>(n);
    }
#endif
}

} // namespace systems::leal::campello_net::crypto
