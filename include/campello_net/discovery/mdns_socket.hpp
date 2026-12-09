#pragma once

#include "campello_net/discovery/mdns_engine.hpp"
#include "campello_net/transport/address.hpp"

#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

/// The mDNS engine's network: the interfaces to work on, and one socket per
/// address family on port 5353, shared with other mDNS software on the
/// machine (the system's responder, Avahi, browsers). Each packet received
/// says which interface it came in on (IP_PKTINFO), and each multicast goes
/// out on a chosen interface, so answers carry that interface's addresses.
namespace systems::leal::campello_net::discovery::mdns {

/// The interfaces that are up and multicast-capable, with their addresses;
/// not loopback or point-to-point (VPN) ones, nor Apple's AWDL.
[[nodiscard]] std::vector<Interface> list_interfaces();

/// This machine's host name, as the system reports it.
[[nodiscard]] std::string system_host_name();

struct Received {
    std::vector<std::uint8_t> bytes;
    transport::Address from;
    std::uint32_t interface = 0;
    Family family = Family::v4;
};

class Sockets {
public:
    Sockets() noexcept = default;
    ~Sockets();
    Sockets(const Sockets&) = delete;
    Sockets& operator=(const Sockets&) = delete;

    /// Opens port 5353 for IPv4 and IPv6. True if at least one opened;
    /// else false, and why in `error`.
    bool open(std::string& error);
    void close() noexcept;
    [[nodiscard]] bool is_open() const noexcept;

    /// Joins the mDNS group on each interface (and forgets ones gone).
    void join(const std::vector<Interface>& interfaces);

    /// Sends a packet the engine made. False if it couldn't go.
    bool send(const Outgoing& packet, const std::vector<Interface>& interfaces);

    /// The packets waiting, without blocking.
    [[nodiscard]] std::vector<Received> receive();

private:
    std::intptr_t v4_ = -1;
    std::intptr_t v6_ = -1;
    std::set<std::pair<std::uint32_t, std::uint32_t>> joined_v4_; // interface, address
    std::set<std::uint32_t> joined_v6_;
};

} // namespace systems::leal::campello_net::discovery::mdns
