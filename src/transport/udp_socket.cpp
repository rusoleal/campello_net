#include "campello_net/transport/udp_socket.hpp"

#include "campello_net/detail/config.hpp"

#ifdef CAMPELLO_NET_PLATFORM_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <cstring>
#include <utility>

namespace systems::leal::campello_net::transport {

namespace {

#ifdef CAMPELLO_NET_PLATFORM_WIN32
using SocketType = SOCKET;
const std::intptr_t CLOSED = static_cast<std::intptr_t>(INVALID_SOCKET);
using LengthType = int;

struct WsaLifetime {
    WsaLifetime() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
    ~WsaLifetime() {
        WSACleanup();
    }
};
#else
using SocketType = int;
constexpr std::intptr_t CLOSED = -1;
using LengthType = socklen_t;
#endif

SocketType native(std::intptr_t s) noexcept {
    return static_cast<SocketType>(s);
}

void close_native(std::intptr_t s) noexcept {
#ifdef CAMPELLO_NET_PLATFORM_WIN32
    ::closesocket(native(s));
#else
    ::close(native(s));
#endif
}

bool set_non_blocking(SocketType s) noexcept {
#ifdef CAMPELLO_NET_PLATFORM_WIN32
    u_long mode = 1;
    return ::ioctlsocket(s, FIONBIO, &mode) == 0;
#else
    const int flags = ::fcntl(s, F_GETFL, 0);
    return flags >= 0 && ::fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

/// Waits up to `timeout` for `s` to have a datagram. True if it has one.
bool wait_readable(SocketType s, std::chrono::milliseconds timeout) noexcept {
#ifdef CAMPELLO_NET_PLATFORM_WIN32
    WSAPOLLFD pfd{};
    pfd.fd = s;
    pfd.events = POLLRDNORM;
    return ::WSAPoll(&pfd, 1, static_cast<INT>(timeout.count())) > 0;
#else
    pollfd pfd{};
    pfd.fd = s;
    pfd.events = POLLIN;
    int ready = 0;
    do {
        ready = ::poll(&pfd, 1, static_cast<int>(timeout.count()));
    } while (ready < 0 && errno == EINTR);
    return ready > 0;
#endif
}

} // namespace

UdpSocket::UdpSocket() noexcept : socket_(CLOSED) {
#ifdef CAMPELLO_NET_PLATFORM_WIN32
    static WsaLifetime wsa;
#endif
}

UdpSocket::~UdpSocket() {
    close();
}

UdpSocket::UdpSocket(UdpSocket&& other) noexcept : socket_(std::exchange(other.socket_, CLOSED)) {}

UdpSocket& UdpSocket::operator=(UdpSocket&& other) noexcept {
    if (this != &other) {
        close();
        socket_ = std::exchange(other.socket_, CLOSED);
    }
    return *this;
}

bool UdpSocket::open(const Address& local, const Options& options) {
    close();
    if (!local.is_valid())
        return false;
    SocketType s = ::socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    bool v6 = static_cast<std::intptr_t>(s) != CLOSED;
    if (v6) {
        int v6only = 0;
        ::setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6only), sizeof(v6only));
    } else {
        s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (static_cast<std::intptr_t>(s) == CLOSED)
            return false;
    }
    const int on = 1;
    if (options.reuse_address) {
        ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof(on));
#ifdef SO_REUSEPORT
        // BSD and macOS share a UDP port only with SO_REUSEPORT as well.
        ::setsockopt(s, SOL_SOCKET, SO_REUSEPORT, reinterpret_cast<const char*>(&on), sizeof(on));
#endif
    }
    if (options.broadcast)
        ::setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof(on));

    bool bound = false;
    if (v6) {
        bound = ::bind(s, reinterpret_cast<const sockaddr*>(local.raw_storage()),
                       static_cast<LengthType>(local.raw_storage_size())) == 0;
    } else {
        // An IPv4-only socket: bind the IPv4 address of an IPv4-mapped one.
        sockaddr_in sin{};
        sin.sin_family = AF_INET;
        sin.sin_port = htons(local.port());
        const auto* ss = reinterpret_cast<const sockaddr_storage*>(local.raw_storage());
        if (ss->ss_family == AF_INET6) {
            const auto* sin6 = reinterpret_cast<const sockaddr_in6*>(ss);
            std::memcpy(&sin.sin_addr, &sin6->sin6_addr.s6_addr[12], 4);
        } else if (ss->ss_family == AF_INET) {
            sin.sin_addr = reinterpret_cast<const sockaddr_in*>(ss)->sin_addr;
        }
        bound = ::bind(s, reinterpret_cast<const sockaddr*>(&sin), sizeof(sin)) == 0;
    }
    if (!bound || !set_non_blocking(s)) {
        close_native(static_cast<std::intptr_t>(s));
        return false;
    }
    socket_ = static_cast<std::intptr_t>(s);
    return true;
}

void UdpSocket::close() noexcept {
    if (socket_ != CLOSED) {
        close_native(socket_);
        socket_ = CLOSED;
    }
}

bool UdpSocket::is_open() const noexcept {
    return socket_ != CLOSED;
}

Address UdpSocket::local_address() const {
    Address address;
    if (socket_ == CLOSED)
        return address;
    sockaddr_storage ss{};
    LengthType length = sizeof(ss);
    if (::getsockname(native(socket_), reinterpret_cast<sockaddr*>(&ss), &length) != 0)
        return address;
    address.set_raw_storage(reinterpret_cast<const std::byte*>(&ss), static_cast<std::uint8_t>(length));
    return address;
}

bool UdpSocket::send_to(const Address& to, std::span<const std::uint8_t> data) {
    if (socket_ == CLOSED || !to.is_valid())
        return false;
    const auto sent =
        ::sendto(native(socket_), reinterpret_cast<const char*>(data.data()), static_cast<LengthType>(data.size()), 0,
                 reinterpret_cast<const sockaddr*>(to.raw_storage()), static_cast<LengthType>(to.raw_storage_size()));
    return sent >= 0 && static_cast<std::size_t>(sent) == data.size();
}

std::optional<std::size_t> UdpSocket::receive_from(std::span<std::uint8_t> buffer, Address& from,
                                                   std::chrono::milliseconds timeout) {
    if (socket_ == CLOSED)
        return std::nullopt;
    if (timeout.count() > 0 && !wait_readable(native(socket_), timeout))
        return std::nullopt;
    sockaddr_storage ss{};
    LengthType length = sizeof(ss);
    const auto received =
        ::recvfrom(native(socket_), reinterpret_cast<char*>(buffer.data()), static_cast<LengthType>(buffer.size()), 0,
                   reinterpret_cast<sockaddr*>(&ss), &length);
    if (received < 0) {
#ifdef CAMPELLO_NET_PLATFORM_WIN32
        // A datagram larger than the buffer: what fit was received.
        if (::WSAGetLastError() == WSAEMSGSIZE) {
            from.set_raw_storage(reinterpret_cast<const std::byte*>(&ss), static_cast<std::uint8_t>(length));
            return buffer.size();
        }
#endif
        return std::nullopt;
    }
    from.set_raw_storage(reinterpret_cast<const std::byte*>(&ss), static_cast<std::uint8_t>(length));
    return static_cast<std::size_t>(received);
}

} // namespace systems::leal::campello_net::transport
