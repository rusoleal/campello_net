#pragma once

#include "campello_net/transport/address.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace systems::leal::campello_net::transport {

/// A plain UDP socket: datagrams in and out as they are, with no
/// campello_net framing. For protocols other programs speak (OSC, Art-Net,
/// sACN, syslog), where UdpTransport's packet header doesn't belong.
///
/// Dual-stack: it opens an IPv6 socket that also takes IPv4 (addresses
/// are IPv4-mapped, as Address stores them), or IPv4 only where IPv6 isn't
/// available. Non-blocking; receive_from() can wait for a datagram up to a
/// timeout, so a listener thread can block on it without spinning.
///
/// Not thread-safe: use one socket from one thread at a time (a listener
/// thread may own it; close() it from that thread, or after joining it).
///
/// @code
/// UdpSocket socket;
/// if (socket.open(Address(7000))) {
///     std::array<std::uint8_t, 1500> buffer;
///     Address from;
///     if (auto n = socket.receive_from(buffer, from, std::chrono::milliseconds(100))) {
///         handle(std::span(buffer).first(*n), from);
///     }
/// }
/// @endcode
class UdpSocket {
public:
    struct Options {
        /// Let other sockets bind the same port (SO_REUSEADDR, and
        /// SO_REUSEPORT where it exists), as several listeners of a
        /// broadcast do.
        bool reuse_address = false;
        /// Allow sending to broadcast addresses (SO_BROADCAST).
        bool broadcast = false;
    };

    UdpSocket() noexcept;
    ~UdpSocket();
    UdpSocket(UdpSocket&& other) noexcept;
    UdpSocket& operator=(UdpSocket&& other) noexcept;
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    /// Opens the socket bound to `local`: Address(port) for any interface,
    /// port 0 for one the system picks (local_address() says which).
    /// Closes the socket first if it was open. False if the port is taken
    /// or the system refuses.
    bool open(const Address& local, const Options& options);
    bool open(const Address& local) {
        return open(local, Options{});
    }
    void close() noexcept;
    [[nodiscard]] bool is_open() const noexcept;

    /// The address the socket is bound to (its port once the system has
    /// picked one); invalid if closed.
    [[nodiscard]] Address local_address() const;

    /// Sends `data` as one datagram. False if it couldn't be sent now (the
    /// socket is closed, the address unreachable, or the send buffer full).
    bool send_to(const Address& to, std::span<const std::uint8_t> data);

    /// Receives the next datagram into `buffer`, its sender into `from`.
    /// Waits up to `timeout` for one (zero: doesn't wait). Its size, or
    /// nothing if none arrived or the socket is closed. A datagram larger
    /// than `buffer` is cut to its size.
    std::optional<std::size_t> receive_from(std::span<std::uint8_t> buffer, Address& from,
                                            std::chrono::milliseconds timeout = std::chrono::milliseconds(0));

private:
    std::intptr_t socket_;
};

} // namespace systems::leal::campello_net::transport
