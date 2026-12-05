#include "campello_net/transport/udp_socket.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <vector>

using namespace systems::leal::campello_net::transport;
using namespace std::chrono_literals;

namespace {

/// A socket on a port the system picks, and its loopback address.
struct Endpoint {
    UdpSocket socket;
    Address address;

    Endpoint() {
        REQUIRE(socket.open(Address(std::uint16_t{0})));
        const std::uint16_t port = socket.local_address().port();
        REQUIRE(port != 0);
        address = Address("127.0.0.1", port);
    }
};

} // namespace

TEST_CASE("UdpSocket sends and receives plain datagrams") {
    Endpoint a;
    Endpoint b;
    const std::vector<std::uint8_t> message{'/', 'g', 'o', 0, ',', 0, 0, 0};
    REQUIRE(a.socket.send_to(b.address, message));

    std::array<std::uint8_t, 64> buffer{};
    Address from;
    const auto n = b.socket.receive_from(buffer, from, 1000ms);
    REQUIRE(n.has_value());
    CHECK(*n == message.size());
    CHECK(std::vector<std::uint8_t>(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(*n)) == message);
    CHECK(from.port() == a.address.port());
    CHECK(from.ip() == "127.0.0.1");

    // And back, to the address it came from.
    REQUIRE(b.socket.send_to(from, message));
    CHECK(a.socket.receive_from(buffer, from, 1000ms).has_value());
}

TEST_CASE("UdpSocket waits up to its timeout, or not at all") {
    Endpoint a;
    std::array<std::uint8_t, 16> buffer{};
    Address from;
    CHECK_FALSE(a.socket.receive_from(buffer, from).has_value());

    const auto start = std::chrono::steady_clock::now();
    CHECK_FALSE(a.socket.receive_from(buffer, from, 60ms).has_value());
    CHECK(std::chrono::steady_clock::now() - start >= 40ms);
}

TEST_CASE("UdpSocket cuts a datagram larger than the buffer") {
    Endpoint a;
    Endpoint b;
    const std::vector<std::uint8_t> message(100, 7);
    REQUIRE(a.socket.send_to(b.address, message));
    std::array<std::uint8_t, 10> small{};
    Address from;
    const auto n = b.socket.receive_from(small, from, 1000ms);
    REQUIRE(n.has_value());
    CHECK(*n == small.size());
    CHECK(small[9] == 7);
}

TEST_CASE("UdpSocket refuses a port in use unless both reuse it") {
    UdpSocket first;
    REQUIRE(first.open(Address(std::uint16_t{0})));
    const std::uint16_t port = first.local_address().port();
    UdpSocket second;
    CHECK_FALSE(second.open(Address(port)));
    CHECK_FALSE(second.is_open());

    UdpSocket shared_a;
    UdpSocket shared_b;
    REQUIRE(shared_a.open(Address(std::uint16_t{0}), {.reuse_address = true}));
    CHECK(shared_b.open(Address(shared_a.local_address().port()), {.reuse_address = true}));
}

TEST_CASE("A closed or moved-from UdpSocket does nothing") {
    UdpSocket socket;
    std::array<std::uint8_t, 4> buffer{};
    Address from;
    CHECK_FALSE(socket.is_open());
    CHECK_FALSE(socket.send_to(Address("127.0.0.1", 9), buffer));
    CHECK_FALSE(socket.receive_from(buffer, from, 10ms).has_value());
    CHECK_FALSE(socket.local_address().is_valid());

    REQUIRE(socket.open(Address(std::uint16_t{0})));
    UdpSocket moved(std::move(socket));
    CHECK(moved.is_open());
    CHECK_FALSE(socket.is_open()); // NOLINT(bugprone-use-after-move): moved-from is closed
    moved.close();
    CHECK_FALSE(moved.is_open());
}
