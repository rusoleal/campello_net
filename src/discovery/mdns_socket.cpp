#if defined(__APPLE__) && !defined(__APPLE_USE_RFC_3542)
#define __APPLE_USE_RFC_3542 // in6_pktinfo and IPV6_RECVPKTINFO as RFC 3542 has them
#endif

#include "campello_net/discovery/mdns_socket.hpp"

#include "campello_net/detail/config.hpp"

#ifdef CAMPELLO_NET_PLATFORM_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
// clang-format off: winsock2.h must come first.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <mswsock.h>
// clang-format on
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstring>
#include <map>

namespace systems::leal::campello_net::discovery::mdns {

namespace {

constexpr std::uint16_t PORT = 5353;
constexpr std::size_t MAX_PACKET = 9000;

#ifdef CAMPELLO_NET_PLATFORM_WIN32
using SocketType = SOCKET;
const std::intptr_t CLOSED = static_cast<std::intptr_t>(INVALID_SOCKET);
using OptionType = char;

struct WsaLifetime {
    WsaLifetime() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
    ~WsaLifetime() {
        WSACleanup();
    }
};

void ensure_winsock() {
    static WsaLifetime lifetime;
}
#else
using SocketType = int;
constexpr std::intptr_t CLOSED = -1;
using OptionType = void;

void ensure_winsock() {}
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

template <typename T> bool set_option(std::intptr_t s, int level, int name, T value) {
    return ::setsockopt(native(s), level, name, reinterpret_cast<const OptionType*>(&value),
                        static_cast<int>(sizeof(value))) == 0;
}

void set_non_blocking(std::intptr_t s) {
#ifdef CAMPELLO_NET_PLATFORM_WIN32
    u_long on = 1;
    ::ioctlsocket(native(s), FIONBIO, &on);
#else
    const int flags = ::fcntl(native(s), F_GETFL, 0);
    ::fcntl(native(s), F_SETFL, flags | O_NONBLOCK);
#endif
}

void set_reuse(std::intptr_t s) {
    set_option(s, SOL_SOCKET, SO_REUSEADDR, 1);
#ifdef SO_REUSEPORT
    set_option(s, SOL_SOCKET, SO_REUSEPORT, 1);
#endif
}

std::uint32_t to_u32(const std::array<std::uint8_t, 4>& a) {
    std::uint32_t v = 0;
    std::memcpy(&v, a.data(), 4); // network order, as in_addr holds it
    return v;
}

/// An Address (IPv4 is stored IPv4-mapped) as a sockaddr for `family`.
bool to_sockaddr(const transport::Address& address, Family family, sockaddr_storage& out, int& length) {
    std::memset(&out, 0, sizeof(out));
    const auto* raw = reinterpret_cast<const sockaddr_storage*>(address.raw_storage());
    if (raw->ss_family == AF_INET) {
        if (family != Family::v4) {
            return false;
        }
        std::memcpy(&out, raw, sizeof(sockaddr_in));
        length = static_cast<int>(sizeof(sockaddr_in));
        return true;
    }
    if (raw->ss_family != AF_INET6) {
        return false;
    }
    const auto* in6 = reinterpret_cast<const sockaddr_in6*>(raw);
    const auto* b = reinterpret_cast<const std::uint8_t*>(&in6->sin6_addr);
    const bool mapped = std::all_of(b, b + 10,
                                    [](std::uint8_t x) {
                                        return x == 0;
                                    }) &&
                        b[10] == 0xff && b[11] == 0xff;
    if (family == Family::v4) {
        if (!mapped) {
            return false;
        }
        auto* in4 = reinterpret_cast<sockaddr_in*>(&out);
        in4->sin_family = AF_INET;
        in4->sin_port = in6->sin6_port;
        std::memcpy(&in4->sin_addr, b + 12, 4);
        length = static_cast<int>(sizeof(sockaddr_in));
        return true;
    }
    if (mapped) {
        return false;
    }
    std::memcpy(&out, in6, sizeof(sockaddr_in6));
    length = static_cast<int>(sizeof(sockaddr_in6));
    return true;
}

transport::Address from_sockaddr(const sockaddr_storage& from) {
    char text[INET6_ADDRSTRLEN] = {};
    if (from.ss_family == AF_INET) {
        const auto* in4 = reinterpret_cast<const sockaddr_in*>(&from);
        inet_ntop(AF_INET, &in4->sin_addr, text, sizeof(text));
        return transport::Address(text, ntohs(in4->sin_port));
    }
    // IPv6 as received, scope (interface) included, so a reply reaches a
    // link-local sender.
    transport::Address address;
    address.set_raw_storage(reinterpret_cast<const std::byte*>(&from), static_cast<std::uint8_t>(sizeof(sockaddr_in6)));
    return address;
}

std::intptr_t open_socket(int family) {
    const std::intptr_t s = static_cast<std::intptr_t>(::socket(family, SOCK_DGRAM, IPPROTO_UDP));
    if (s == CLOSED) {
        return CLOSED;
    }
    set_reuse(s);
    bool ok = true;
    if (family == AF_INET) {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(PORT);
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        ok = ::bind(native(s), reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0;
#ifdef CAMPELLO_NET_PLATFORM_WIN32
        set_option(s, IPPROTO_IP, IP_MULTICAST_TTL, DWORD{255});
        set_option(s, IPPROTO_IP, IP_MULTICAST_LOOP, DWORD{1});
        set_option(s, IPPROTO_IP, IP_PKTINFO, DWORD{1});
#else
        set_option(s, IPPROTO_IP, IP_MULTICAST_TTL, static_cast<unsigned char>(255));
        set_option(s, IPPROTO_IP, IP_MULTICAST_LOOP, static_cast<unsigned char>(1));
#ifdef IP_RECVPKTINFO
        set_option(s, IPPROTO_IP, IP_RECVPKTINFO, 1);
#else
        set_option(s, IPPROTO_IP, IP_PKTINFO, 1);
#endif
#endif
    } else {
        set_option(s, IPPROTO_IPV6, IPV6_V6ONLY, 1);
        sockaddr_in6 local{};
        local.sin6_family = AF_INET6;
        local.sin6_port = htons(PORT);
        local.sin6_addr = in6addr_any;
        ok = ::bind(native(s), reinterpret_cast<const sockaddr*>(&local), sizeof(local)) == 0;
        set_option(s, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, 255);
        set_option(s, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, 1u);
#ifdef CAMPELLO_NET_PLATFORM_WIN32
        set_option(s, IPPROTO_IPV6, IPV6_PKTINFO, DWORD{1});
#else
        set_option(s, IPPROTO_IPV6, IPV6_RECVPKTINFO, 1);
#endif
    }
    if (!ok) {
        close_native(s);
        return CLOSED;
    }
    set_non_blocking(s);
    return s;
}

#ifdef CAMPELLO_NET_PLATFORM_WIN32
LPFN_WSARECVMSG recvmsg_function(std::intptr_t s) {
    static LPFN_WSARECVMSG function = nullptr;
    if (function == nullptr) {
        GUID guid = WSAID_WSARECVMSG;
        DWORD bytes = 0;
        WSAIoctl(native(s), SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid), &function, sizeof(function),
                 &bytes, nullptr, nullptr);
    }
    return function;
}
#endif

/// One datagram from `s`, if any is waiting.
bool receive_one(std::intptr_t s, Family family, Received& out) {
    std::vector<std::uint8_t> buffer(MAX_PACKET);
    sockaddr_storage from{};
    alignas(8) char control[256] = {};
    std::uint32_t interface = 0;
    std::size_t size = 0;
#ifdef CAMPELLO_NET_PLATFORM_WIN32
    const LPFN_WSARECVMSG receive_message = recvmsg_function(s);
    if (receive_message == nullptr) {
        return false;
    }
    WSABUF data{static_cast<ULONG>(buffer.size()), reinterpret_cast<CHAR*>(buffer.data())};
    WSAMSG message{};
    message.name = reinterpret_cast<sockaddr*>(&from);
    message.namelen = sizeof(from);
    message.lpBuffers = &data;
    message.dwBufferCount = 1;
    message.Control = WSABUF{sizeof(control), control};
    DWORD received = 0;
    if (receive_message(native(s), &message, &received, nullptr, nullptr) != 0) {
        return false;
    }
    size = received;
    for (WSACMSGHDR* c = WSA_CMSG_FIRSTHDR(&message); c != nullptr; c = WSA_CMSG_NXTHDR(&message, c)) {
        if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
            IN_PKTINFO info{};
            std::memcpy(&info, WSA_CMSG_DATA(c), sizeof(info));
            interface = info.ipi_ifindex;
        } else if (c->cmsg_level == IPPROTO_IPV6 && c->cmsg_type == IPV6_PKTINFO) {
            IN6_PKTINFO info{};
            std::memcpy(&info, WSA_CMSG_DATA(c), sizeof(info));
            interface = info.ipi6_ifindex;
        }
    }
#else
    iovec data{buffer.data(), buffer.size()};
    msghdr message{};
    message.msg_name = &from;
    message.msg_namelen = sizeof(from);
    message.msg_iov = &data;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    const ssize_t received = ::recvmsg(native(s), &message, 0);
    if (received < 0) {
        return false;
    }
    size = static_cast<std::size_t>(received);
    for (cmsghdr* c = CMSG_FIRSTHDR(&message); c != nullptr; c = CMSG_NXTHDR(&message, c)) {
        if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_PKTINFO) {
            in_pktinfo info{};
            std::memcpy(&info, CMSG_DATA(c), sizeof(info));
            interface = static_cast<std::uint32_t>(info.ipi_ifindex);
        } else if (c->cmsg_level == IPPROTO_IPV6 && c->cmsg_type == IPV6_PKTINFO) {
            in6_pktinfo info{};
            std::memcpy(&info, CMSG_DATA(c), sizeof(info));
            interface = static_cast<std::uint32_t>(info.ipi6_ifindex);
        }
    }
#endif
    buffer.resize(size);
    out.bytes = std::move(buffer);
    out.from = from_sockaddr(from);
    out.interface = interface;
    out.family = family;
    return true;
}

} // namespace

std::vector<Interface> list_interfaces() {
    ensure_winsock();
    std::map<std::uint32_t, Interface> found;
#ifdef CAMPELLO_NET_PLATFORM_WIN32
    ULONG size = 16 * 1024;
    std::vector<std::uint8_t> buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(size);
        result =
            GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                 nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (result != NO_ERROR) {
        return {};
    }
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a != nullptr; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL ||
            (a->Flags & IP_ADAPTER_NO_MULTICAST) != 0) {
            continue;
        }
        const std::uint32_t index = a->IfIndex != 0 ? a->IfIndex : a->Ipv6IfIndex;
        Interface& i = found[index];
        i.index = index;
        i.name = a->AdapterName;
        for (auto* u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
            const sockaddr* sa = u->Address.lpSockaddr;
            if (sa->sa_family == AF_INET) {
                std::array<std::uint8_t, 4> v4{};
                std::memcpy(v4.data(), &reinterpret_cast<const sockaddr_in*>(sa)->sin_addr, 4);
                i.v4.push_back(v4);
            } else if (sa->sa_family == AF_INET6) {
                std::array<std::uint8_t, 16> v6{};
                std::memcpy(v6.data(), &reinterpret_cast<const sockaddr_in6*>(sa)->sin6_addr, 16);
                i.v6.push_back(v6);
            }
        }
    }
#else
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0) {
        return {};
    }
    for (ifaddrs* a = list; a != nullptr; a = a->ifa_next) {
        if (a->ifa_addr == nullptr || a->ifa_name == nullptr) {
            continue;
        }
        const unsigned flags = a->ifa_flags;
        if ((flags & IFF_UP) == 0 || (flags & IFF_RUNNING) == 0 || (flags & IFF_MULTICAST) == 0 ||
            (flags & IFF_LOOPBACK) != 0 || (flags & IFF_POINTOPOINT) != 0) {
            continue;
        }
        const std::string name = a->ifa_name;
        if (name.rfind("awdl", 0) == 0 || name.rfind("llw", 0) == 0) {
            continue; // Apple's peer-to-peer Wi-Fi
        }
        const std::uint32_t index = ::if_nametoindex(a->ifa_name);
        if (index == 0) {
            continue;
        }
        const sockaddr* sa = a->ifa_addr;
        if (sa->sa_family != AF_INET && sa->sa_family != AF_INET6) {
            continue;
        }
        Interface& i = found[index];
        i.index = index;
        i.name = name;
        if (sa->sa_family == AF_INET) {
            std::array<std::uint8_t, 4> v4{};
            std::memcpy(v4.data(), &reinterpret_cast<const sockaddr_in*>(sa)->sin_addr, 4);
            i.v4.push_back(v4);
        } else {
            std::array<std::uint8_t, 16> v6{};
            std::memcpy(v6.data(), &reinterpret_cast<const sockaddr_in6*>(sa)->sin6_addr, 16);
            i.v6.push_back(v6);
        }
    }
    ::freeifaddrs(list);
#endif
    std::vector<Interface> out;
    for (auto& [index, i] : found) {
        if (!i.v4.empty() || !i.v6.empty()) {
            std::sort(i.v4.begin(), i.v4.end());
            std::sort(i.v6.begin(), i.v6.end());
            out.push_back(std::move(i));
        }
    }
    return out;
}

std::string system_host_name() {
    ensure_winsock();
    char name[256] = {};
    if (::gethostname(name, sizeof(name) - 1) != 0) {
        return {};
    }
    return name;
}

Sockets::~Sockets() {
    close();
}

bool Sockets::open(std::string& error) {
    close();
    ensure_winsock();
    v4_ = open_socket(AF_INET);
    v6_ = open_socket(AF_INET6);
    if (v4_ == CLOSED && v6_ == CLOSED) {
        error = "couldn't open UDP port 5353 for mDNS";
        return false;
    }
    return true;
}

void Sockets::close() noexcept {
    for (std::intptr_t* s : {&v4_, &v6_}) {
        if (*s != CLOSED) {
            close_native(*s);
        }
        *s = CLOSED;
    }
    joined_v4_.clear();
    joined_v6_.clear();
}

bool Sockets::is_open() const noexcept {
    return v4_ != CLOSED || v6_ != CLOSED;
}

void Sockets::join(const std::vector<Interface>& interfaces) {
    std::set<std::pair<std::uint32_t, std::uint32_t>> want_v4;
    std::set<std::uint32_t> want_v6;
    for (const Interface& i : interfaces) {
        if (v4_ != CLOSED && !i.v4.empty()) {
            want_v4.insert({i.index, to_u32(i.v4.front())});
        }
        if (v6_ != CLOSED && !i.v6.empty()) {
            want_v6.insert(i.index);
        }
    }
    for (const auto& [index, address] : want_v4) {
        if (joined_v4_.count({index, address}) != 0) {
            continue;
        }
        ip_mreq request{};
        inet_pton(AF_INET, "224.0.0.251", &request.imr_multiaddr);
        std::memcpy(&request.imr_interface, &address, 4);
        set_option(v4_, IPPROTO_IP, IP_ADD_MEMBERSHIP, request); // fails if already joined: fine
    }
    for (const std::uint32_t index : want_v6) {
        if (joined_v6_.count(index) != 0) {
            continue;
        }
        ipv6_mreq request{};
        inet_pton(AF_INET6, "ff02::fb", &request.ipv6mr_multiaddr);
        request.ipv6mr_interface = static_cast<decltype(request.ipv6mr_interface)>(index);
        set_option(v6_, IPPROTO_IPV6, IPV6_JOIN_GROUP, request);
    }
    // An interface gone or renumbered: the system dropped its membership.
    joined_v4_ = std::move(want_v4);
    joined_v6_ = std::move(want_v6);
}

bool Sockets::send(const Outgoing& packet, const std::vector<Interface>& interfaces) {
    const std::intptr_t s = packet.family == Family::v4 ? v4_ : v6_;
    if (s == CLOSED) {
        return false;
    }
    sockaddr_storage to{};
    int length = 0;
    if (packet.to) {
        if (!to_sockaddr(*packet.to, packet.family, to, length)) {
            return false;
        }
    } else {
        const auto interface = std::find_if(interfaces.begin(), interfaces.end(), [&](const Interface& i) {
            return i.index == packet.interface;
        });
        if (interface == interfaces.end()) {
            return false;
        }
        if (packet.family == Family::v4) {
            if (interface->v4.empty()) {
                return false;
            }
            in_addr out{};
            std::memcpy(&out, interface->v4.front().data(), 4);
            set_option(s, IPPROTO_IP, IP_MULTICAST_IF, out);
            auto* in4 = reinterpret_cast<sockaddr_in*>(&to);
            in4->sin_family = AF_INET;
            in4->sin_port = htons(PORT);
            inet_pton(AF_INET, "224.0.0.251", &in4->sin_addr);
            length = static_cast<int>(sizeof(sockaddr_in));
        } else {
#ifdef CAMPELLO_NET_PLATFORM_WIN32
            set_option(s, IPPROTO_IPV6, IPV6_MULTICAST_IF, DWORD{packet.interface});
#else
            set_option(s, IPPROTO_IPV6, IPV6_MULTICAST_IF, static_cast<unsigned>(packet.interface));
#endif
            auto* in6 = reinterpret_cast<sockaddr_in6*>(&to);
            in6->sin6_family = AF_INET6;
            in6->sin6_port = htons(PORT);
            in6->sin6_scope_id = packet.interface;
            inet_pton(AF_INET6, "ff02::fb", &in6->sin6_addr);
            length = static_cast<int>(sizeof(sockaddr_in6));
        }
    }
#ifdef CAMPELLO_NET_PLATFORM_WIN32
    const int sent = ::sendto(native(s), reinterpret_cast<const char*>(packet.bytes.data()),
                              static_cast<int>(packet.bytes.size()), 0, reinterpret_cast<const sockaddr*>(&to), length);
    return sent == static_cast<int>(packet.bytes.size());
#else
    const ssize_t sent = ::sendto(native(s), packet.bytes.data(), packet.bytes.size(), 0,
                                  reinterpret_cast<const sockaddr*>(&to), static_cast<socklen_t>(length));
    return sent == static_cast<ssize_t>(packet.bytes.size());
#endif
}

std::vector<Received> Sockets::receive() {
    std::vector<Received> out;
    for (const auto& [s, family] : {std::pair{v4_, Family::v4}, std::pair{v6_, Family::v6}}) {
        if (s == CLOSED) {
            continue;
        }
        for (int i = 0; i < 256; ++i) {
            Received packet;
            if (!receive_one(s, family, packet)) {
                break;
            }
            out.push_back(std::move(packet));
        }
    }
    return out;
}

} // namespace systems::leal::campello_net::discovery::mdns
