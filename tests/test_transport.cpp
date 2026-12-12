#include <campello_net/transport/loopback_transport.hpp>
#ifndef CAMPELLO_NET_PLATFORM_WASM
#include <campello_net/transport/udp_socket.hpp>
#include <campello_net/transport/udp_transport.hpp>
#endif
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstring>
#include <deque>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace systems::leal::campello_net::transport;

TEST_CASE("Address constructs from port and string", "[transport][address]") {
    Address a(12345);
    REQUIRE(a.is_valid());
    REQUIRE(a.port() == 12345);

    Address b("127.0.0.1", 54321);
    REQUIRE(b.is_valid());
    REQUIRE(b.port() == 54321);
    REQUIRE(b.ip() == "127.0.0.1");
}

TEST_CASE("PacketHeader serializes and deserializes", "[transport][packet]") {
    PacketHeader hdr{};
    hdr.packet_type = 1;
    hdr.set_reliability(PacketReliability::ReliableOrdered);
    hdr.set_channel(2);
    hdr.sequence = 42;
    hdr.ack = 7;
    hdr.ack_bits = 0xFF00FF00;
    hdr.payload_len = 100;
    hdr.frag_index = 1;
    hdr.frag_count = 3;

    uint8_t buffer[PacketHeader::SIZE] = {};
    REQUIRE(hdr.serialize(buffer, sizeof(buffer)));

    PacketHeader decoded{};
    REQUIRE(decoded.deserialize(buffer, sizeof(buffer)));
    REQUIRE(decoded.packet_type == 1);
    REQUIRE(decoded.reliability() == PacketReliability::ReliableOrdered);
    REQUIRE(decoded.channel() == 2);
    REQUIRE(decoded.sequence == 42);
    REQUIRE(decoded.ack == 7);
    REQUIRE(decoded.ack_bits == 0xFF00FF00);
    REQUIRE(decoded.payload_len == 100);
    REQUIRE(decoded.frag_index == 1);
    REQUIRE(decoded.frag_count == 3);
}

#ifndef CAMPELLO_NET_PLATFORM_WASM

TEST_CASE("Two transports exchange unreliable packets", "[transport]") {
    Address server_addr(17777);
    UdpTransport server;
    UdpTransport client;

    REQUIRE(server.bind(server_addr));
    REQUIRE(client.connect(Address("127.0.0.1", 17777)));

    for (int i = 0; i < 20; ++i) {
        server.poll();
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    REQUIRE(client.is_connected());

    const char* msg = "hello unreliable";
    REQUIRE(client.send(reinterpret_cast<const uint8_t*>(msg), std::strlen(msg), PacketReliability::Unreliable));

    for (int i = 0; i < 20; ++i) {
        server.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    uint8_t buffer[256] = {};
    std::size_t len = 0;
    Address sender;
    REQUIRE(server.pop_receive(buffer, sizeof(buffer), len, sender));
    REQUIRE(len == std::strlen(msg));
    REQUIRE(std::string_view(reinterpret_cast<char*>(buffer), len) == msg);
}

TEST_CASE("Reliable ordered delivery", "[transport]") {
    Address server_addr(17778);
    UdpTransport server;
    UdpTransport client;

    REQUIRE(server.bind(server_addr));
    REQUIRE(client.connect(Address("127.0.0.1", 17778)));

    for (int i = 0; i < 20; ++i) {
        server.poll();
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    REQUIRE(client.is_connected());

    for (int i = 0; i < 5; ++i) {
        std::string msg = "packet " + std::to_string(i);
        REQUIRE(
            client.send(reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), PacketReliability::ReliableOrdered));
    }

    std::vector<std::string> received;
    for (int attempt = 0; attempt < 200 && received.size() < 5; ++attempt) {
        server.poll();
        client.poll();

        uint8_t buffer[256] = {};
        std::size_t len = 0;
        Address sender;
        while (server.pop_receive(buffer, sizeof(buffer), len, sender)) {
            received.emplace_back(reinterpret_cast<char*>(buffer), len);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    REQUIRE(received.size() == 5);
    for (int i = 0; i < 5; ++i) {
        REQUIRE(received[static_cast<std::size_t>(i)] == "packet " + std::to_string(i));
    }
}

TEST_CASE("Large message fragmentation and reassembly", "[transport]") {
    Address server_addr(17779);
    UdpTransport server;
    UdpTransport client;

    REQUIRE(server.bind(server_addr));
    REQUIRE(client.connect(Address("127.0.0.1", 17779)));

    for (int i = 0; i < 20; ++i) {
        server.poll();
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    REQUIRE(client.is_connected());

    std::vector<uint8_t> large_payload(MAX_PAYLOAD_SIZE * 3 + 100, 0xAB);
    REQUIRE(client.send(large_payload.data(), large_payload.size(), PacketReliability::Unreliable));

    std::vector<uint8_t> received;
    for (int attempt = 0; attempt < 200 && received.empty(); ++attempt) {
        server.poll();
        client.poll();

        uint8_t buffer[8192] = {};
        std::size_t len = 0;
        Address sender;
        while (server.pop_receive(buffer, sizeof(buffer), len, sender)) {
            received.assign(buffer, buffer + len);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    REQUIRE(received.size() == large_payload.size());
    REQUIRE(received == large_payload);
}

namespace {

/// Message `i` of a test stream: its length and bytes follow from `i`, so
/// the receiver can check each one. Every fourth is large (many fragments,
/// up to the 255-fragment limit), the others a few bytes.
std::vector<uint8_t> stream_message(int i) {
    const std::size_t sizes[] = {MAX_PAYLOAD_SIZE * 255, 40, MAX_PAYLOAD_SIZE * 33 + 7, 3};
    const std::size_t size = i % 4 == 0 ? sizes[(i / 4) % 4] : static_cast<std::size_t>(5 + i % 11);
    std::vector<uint8_t> m(size);
    for (std::size_t k = 0; k < size; ++k)
        m[k] = static_cast<uint8_t>(i * 31 + static_cast<int>(k) * 7);
    m[0] = static_cast<uint8_t>(i);
    return m;
}

/// Sends `count` messages from client to server through `relay` (or
/// directly) and checks they arrive whole: in order if `ordered`.
void check_reliable_stream(PacketReliability reliability, int count, uint16_t server_port, uint16_t connect_port,
                           const std::function<void()>& relay) {
    UdpTransport server;
    UdpTransport client;
    REQUIRE(server.bind(Address(server_port)));
    REQUIRE(client.connect(Address("127.0.0.1", connect_port)));
    for (int i = 0; i < 40 && !client.is_connected(); ++i) {
        server.poll();
        client.poll();
        if (relay)
            relay();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(client.is_connected());

    for (int i = 0; i < count; ++i) {
        const auto m = stream_message(i);
        REQUIRE(client.send(m.data(), m.size(), reliability));
    }

    std::vector<std::vector<uint8_t>> received;
    std::vector<uint8_t> buffer(MAX_PAYLOAD_SIZE * 256);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (received.size() < static_cast<std::size_t>(count) && std::chrono::steady_clock::now() < until) {
        client.poll();
        if (relay)
            relay();
        server.poll();
        if (relay)
            relay();
        std::size_t len = 0;
        Address sender;
        while (server.pop_receive(buffer.data(), buffer.size(), len, sender))
            received.emplace_back(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(len));
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    REQUIRE(received.size() == static_cast<std::size_t>(count));
    if (reliability == PacketReliability::ReliableOrdered) {
        for (int i = 0; i < count; ++i)
            REQUIRE(received[static_cast<std::size_t>(i)] == stream_message(i));
    } else {
        std::vector<bool> seen(static_cast<std::size_t>(count), false);
        for (const auto& m : received) {
            REQUIRE(!m.empty());
            // The first byte names it; its length and bytes must match.
            bool matched = false;
            for (int i = m[0]; i < count; i += 256) {
                if (!seen[static_cast<std::size_t>(i)] && m == stream_message(i)) {
                    seen[static_cast<std::size_t>(i)] = true;
                    matched = true;
                    break;
                }
            }
            REQUIRE(matched);
        }
    }
}

/// A bad network between two ports: drops `loss` of the datagrams each way,
/// holds some back to send after later ones, and sometimes sends one twice.
class LossyRelay {
public:
    LossyRelay(uint16_t port, uint16_t server_port, double loss) : server_("127.0.0.1", server_port), loss_(loss) {
        REQUIRE(socket_.open(Address(port)));
    }

    void operator()() {
        std::array<uint8_t, 2048> buffer{};
        Address from;
        while (auto n = socket_.receive_from(buffer, from, std::chrono::milliseconds(0))) {
            const bool from_server = from.port() == server_.port();
            if (!from_server)
                client_ = from;
            if (from_server && !client_.is_valid())
                continue;
            const Address to = from_server ? client_ : server_;
            std::vector<uint8_t> datagram(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(*n));
            const double roll = dice_(random_);
            if (roll < loss_)
                continue; // lost
            if (roll < loss_ * 2.0) {
                held_.push_back({to, std::move(datagram)}); // late
                continue;
            }
            socket_.send_to(to, datagram);
            if (roll > 1.0 - loss_ / 2.0)
                socket_.send_to(to, datagram); // twice
        }
        // The held-back ones go out after the ones that overtook them.
        while (held_.size() > 3) {
            socket_.send_to(held_.front().first, held_.front().second);
            held_.pop_front();
        }
    }

private:
    UdpSocket socket_;
    Address server_;
    Address client_;
    double loss_;
    std::deque<std::pair<Address, std::vector<uint8_t>>> held_;
    std::mt19937 random_{1234};
    std::uniform_real_distribution<double> dice_{0.0, 1.0};
};

} // namespace

TEST_CASE("Reliable ordered: large and small messages arrive whole and in order", "[transport][reliable]") {
    check_reliable_stream(PacketReliability::ReliableOrdered, 24, 17790, 17790, nullptr);
}

TEST_CASE("Reliable unordered: large and small messages arrive whole, once each", "[transport][reliable]") {
    check_reliable_stream(PacketReliability::ReliableUnordered, 24, 17791, 17791, nullptr);
}

TEST_CASE("Reliable ordered survives loss, reordering and duplicates", "[transport][reliable]") {
    LossyRelay relay(17793, 17792, 0.05);
    check_reliable_stream(PacketReliability::ReliableOrdered, 24, 17792, 17793, std::ref(relay));
}

TEST_CASE("Reliable unordered survives loss, reordering and duplicates", "[transport][reliable]") {
    LossyRelay relay(17795, 17794, 0.05);
    check_reliable_stream(PacketReliability::ReliableUnordered, 24, 17794, 17795, std::ref(relay));
}

TEST_CASE("A message past 255 fragments is refused", "[transport][reliable]") {
    UdpTransport client;
    REQUIRE(client.connect(Address("127.0.0.1", 17796)));
    std::vector<uint8_t> big(MAX_PAYLOAD_SIZE * 255 + 1, 1);
    REQUIRE_FALSE(client.send(big.data(), big.size(), PacketReliability::ReliableOrdered));
}

TEST_CASE("RTT is measured after reliable exchange", "[transport]") {
    Address server_addr(17780);
    UdpTransport server;
    UdpTransport client;

    REQUIRE(server.bind(server_addr));
    REQUIRE(client.connect(Address("127.0.0.1", 17780)));

    for (int i = 0; i < 20; ++i) {
        server.poll();
        client.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    REQUIRE(client.is_connected());

    std::string msg = "ping";
    client.send(reinterpret_cast<const uint8_t*>(msg.data()), msg.size(), PacketReliability::ReliableOrdered);

    for (int i = 0; i < 100; ++i) {
        server.poll();
        client.poll();

        uint8_t buffer[256] = {};
        std::size_t len = 0;
        Address sender;
        while (server.pop_receive(buffer, sizeof(buffer), len, sender)) {
            server.send_to(sender, buffer, len, PacketReliability::ReliableOrdered);
        }
        while (client.pop_receive(buffer, sizeof(buffer), len, sender)) {
            // echoed back
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    float rtt = client.rtt();
    REQUIRE(rtt > 0.0f);
    REQUIRE(rtt < 0.5f);
}

namespace {

/// A fake peer on a plain socket: counts the transport's handshakes and
/// answers them when told to.
struct HandshakePeer {
    UdpSocket socket;
    Address transport_address;
    int handshakes = 0;

    explicit HandshakePeer(std::uint16_t port) {
        REQUIRE(socket.open(Address(port)));
    }

    /// Reads for `ms`, polling `transport` (and answering each handshake if `answer`).
    void run(UdpTransport& transport, int ms, bool answer) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < until) {
            transport.poll();
            std::array<std::uint8_t, 1500> buffer{};
            Address from;
            while (auto n = socket.receive_from(buffer, from)) {
                PacketHeader hdr;
                if (*n < PacketHeader::SIZE || !hdr.deserialize(buffer.data(), PacketHeader::SIZE))
                    continue;
                if (hdr.packet_type != static_cast<std::uint8_t>(PacketType::Handshake))
                    continue;
                ++handshakes;
                transport_address = from;
                if (answer)
                    send_handshake(from);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    void send_handshake(const Address& to) {
        PacketHeader hdr;
        hdr.packet_type = static_cast<std::uint8_t>(PacketType::Handshake);
        hdr.set_reliability(PacketReliability::Unreliable);
        std::array<std::uint8_t, PacketHeader::SIZE> bytes{};
        REQUIRE(hdr.serialize(bytes.data(), bytes.size()));
        REQUIRE(socket.send_to(to, bytes));
    }
};

} // namespace

TEST_CASE("A client resends its handshake until it's answered", "[transport][handshake]") {
    // Lost handshakes: nobody answers at first, as when the packet is dropped.
    HandshakePeer server(17790);
    UdpTransport client;
    REQUIRE(client.connect(Address("127.0.0.1", 17790)));
    server.run(client, 1000, false);
    REQUIRE(server.handshakes >= 3);
    REQUIRE_FALSE(client.is_connected());

    // Answered: connected, and no more handshakes (nor answers to ours).
    server.run(client, 300, true);
    REQUIRE(client.is_connected());
    const int sent = server.handshakes;
    server.run(client, 500, true);
    REQUIRE(server.handshakes == sent);
}

TEST_CASE("A server answers each handshake once", "[transport][handshake]") {
    // The client's resends get an answer each; the server never starts a
    // handshake exchange of its own (they used to bounce back and forth).
    UdpTransport server;
    REQUIRE(server.bind(Address(17791)));
    HandshakePeer client(17792);
    client.send_handshake(Address("127.0.0.1", 17791));
    client.run(server, 300, false);
    REQUIRE(client.handshakes == 1);
    client.send_handshake(Address("127.0.0.1", 17791));
    client.run(server, 300, false);
    REQUIRE(client.handshakes == 2);
}

#endif // CAMPELLO_NET_PLATFORM_WASM

// ── LoopbackTransport tests ─────────────────────────────────────────────────

TEST_CASE("LoopbackTransport binds and connects instantly", "[transport][loopback]") {
    auto hub = std::make_shared<LoopbackHub>();
    LoopbackTransport server(hub);
    LoopbackTransport client(hub);

    Address server_addr("127.0.0.1", 20000);
    REQUIRE(server.bind(server_addr));
    REQUIRE(client.connect(server_addr));
    REQUIRE(server.is_connected());
    REQUIRE(client.is_connected());
}

TEST_CASE("LoopbackTransport client sends to server", "[transport][loopback]") {
    auto hub = std::make_shared<LoopbackHub>();
    LoopbackTransport server(hub);
    LoopbackTransport client(hub);

    Address server_addr("127.0.0.1", 20001);
    server.bind(server_addr);
    client.connect(server_addr);

    const char* msg = "loopback hello";
    REQUIRE(
        client.send(reinterpret_cast<const uint8_t*>(msg), std::strlen(msg) + 1, PacketReliability::ReliableOrdered));

    server.poll();

    uint8_t buffer[256] = {};
    std::size_t len = 0;
    Address sender;
    REQUIRE(server.pop_receive(buffer, sizeof(buffer), len, sender));
    REQUIRE(len == std::strlen(msg) + 1);
    REQUIRE(std::strcmp(reinterpret_cast<char*>(buffer), "loopback hello") == 0);
    REQUIRE(sender.is_valid());
}

TEST_CASE("LoopbackTransport server broadcasts to multiple clients", "[transport][loopback]") {
    auto hub = std::make_shared<LoopbackHub>();
    LoopbackTransport server(hub);
    LoopbackTransport client1(hub);
    LoopbackTransport client2(hub);

    Address server_addr("127.0.0.1", 20002);
    server.bind(server_addr);
    client1.connect(server_addr);
    client2.connect(server_addr);

    const char* msg = "broadcast";
    REQUIRE(
        server.send(reinterpret_cast<const uint8_t*>(msg), std::strlen(msg) + 1, PacketReliability::ReliableOrdered));

    client1.poll();
    client2.poll();

    uint8_t buffer[256] = {};
    std::size_t len = 0;
    Address sender;

    REQUIRE(client1.pop_receive(buffer, sizeof(buffer), len, sender));
    REQUIRE(len == std::strlen(msg) + 1);
    REQUIRE(std::strcmp(reinterpret_cast<char*>(buffer), "broadcast") == 0);

    REQUIRE(client2.pop_receive(buffer, sizeof(buffer), len, sender));
    REQUIRE(len == std::strlen(msg) + 1);
    REQUIRE(std::strcmp(reinterpret_cast<char*>(buffer), "broadcast") == 0);
}

TEST_CASE("LoopbackTransport server send_to targets specific client", "[transport][loopback]") {
    auto hub = std::make_shared<LoopbackHub>();
    LoopbackTransport server(hub);
    LoopbackTransport client1(hub);
    LoopbackTransport client2(hub);

    Address server_addr("127.0.0.1", 20003);
    server.bind(server_addr);
    client1.connect(server_addr);
    client2.connect(server_addr);

    // Server needs to know client addresses to target them.
    // In real usage NetworkManager maps ClientId → Address.
    // Here we poll the server once to capture client addresses from connect handshake.
    // For simplicity, we use the fact that client addresses are auto-assigned.
    // Instead, we'll just have the clients send something first so the server sees their addresses.
    client1.send(reinterpret_cast<const uint8_t*>("x"), 1, PacketReliability::ReliableOrdered);
    client2.send(reinterpret_cast<const uint8_t*>("x"), 1, PacketReliability::ReliableOrdered);

    server.poll();

    Address c1_addr;
    Address c2_addr;
    {
        uint8_t buf[256];
        std::size_t len = 0;
        REQUIRE(server.pop_receive(buf, sizeof(buf), len, c1_addr));
        REQUIRE(server.pop_receive(buf, sizeof(buf), len, c2_addr));
    }

    // Now send targeted messages
    server.send_to(c1_addr, reinterpret_cast<const uint8_t*>("to c1"), 6, PacketReliability::ReliableOrdered);
    server.send_to(c2_addr, reinterpret_cast<const uint8_t*>("to c2"), 6, PacketReliability::ReliableOrdered);

    client1.poll();
    client2.poll();

    uint8_t buffer[256] = {};
    std::size_t len = 0;
    Address sender;

    REQUIRE(client1.pop_receive(buffer, sizeof(buffer), len, sender));
    REQUIRE(std::strcmp(reinterpret_cast<char*>(buffer), "to c1") == 0);

    REQUIRE(client2.pop_receive(buffer, sizeof(buffer), len, sender));
    REQUIRE(std::strcmp(reinterpret_cast<char*>(buffer), "to c2") == 0);
}

TEST_CASE("LoopbackTransport supports artificial latency", "[transport][loopback]") {
    auto hub = std::make_shared<LoopbackHub>();
    LoopbackTransport server(hub);
    LoopbackTransport client(hub);

    Address server_addr("127.0.0.1", 20004);
    server.bind(server_addr);
    client.connect(server_addr);

    client.set_latency(0.05f); // 50ms one-way

    const char* msg = "delayed";
    client.send(reinterpret_cast<const uint8_t*>(msg), std::strlen(msg) + 1, PacketReliability::ReliableOrdered);

    // Immediately poll — message should not arrive yet
    server.poll();
    uint8_t buffer[256] = {};
    std::size_t len = 0;
    Address sender;
    REQUIRE(!server.pop_receive(buffer, sizeof(buffer), len, sender));

    // Wait for latency, then client must poll to flush its delayed queue
#ifndef CAMPELLO_NET_PLATFORM_WASM
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
#endif
    client.poll();
    server.poll();

    REQUIRE(server.pop_receive(buffer, sizeof(buffer), len, sender));
    REQUIRE(std::strcmp(reinterpret_cast<char*>(buffer), "delayed") == 0);
}

TEST_CASE("LoopbackTransport supports artificial packet loss", "[transport][loopback]") {
    auto hub = std::make_shared<LoopbackHub>();
    LoopbackTransport server(hub);
    LoopbackTransport client(hub);

    Address server_addr("127.0.0.1", 20005);
    server.bind(server_addr);
    client.connect(server_addr);

    client.set_packet_loss(1.0f); // 100% loss

    const char* msg = "lost";
    REQUIRE(
        client.send(reinterpret_cast<const uint8_t*>(msg), std::strlen(msg) + 1, PacketReliability::ReliableOrdered));

    server.poll();

    uint8_t buffer[256] = {};
    std::size_t len = 0;
    Address sender;
    REQUIRE(!server.pop_receive(buffer, sizeof(buffer), len, sender));
}

TEST_CASE("LoopbackTransport RTT and packet_loss queries", "[transport][loopback]") {
    LoopbackTransport t;
    t.set_latency(0.025f);
    t.set_packet_loss(0.1f);

    REQUIRE(t.rtt() == 0.05f);
    REQUIRE(t.packet_loss() == 0.1f);

    Address dummy("127.0.0.1", 1);
    REQUIRE(t.get_connection_rtt(dummy) == 0.05f);
    REQUIRE(t.get_connection_packet_loss(dummy) == 0.1f);
}
