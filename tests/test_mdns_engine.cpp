#include "campello_net/discovery/mdns_engine.hpp"

#include <catch2/catch_test_macros.hpp>
#include <memory>

using namespace systems::leal::campello_net;
using namespace systems::leal::campello_net::discovery;
using namespace systems::leal::campello_net::discovery::mdns;
using std::chrono::milliseconds;
using std::chrono::seconds;

namespace {

const std::string TYPE = "_campello-fui._tcp";

/// Engines on one fake link (interface 1), IPv4 and IPv6, with a fake clock.
/// Multicast reaches every engine, the sender included, as with
/// IP_MULTICAST_LOOP.
struct Net {
    struct Node {
        std::unique_ptr<Engine> engine;
        std::array<std::uint8_t, 4> ip;
        bool connected = true;
    };
    std::vector<Node> nodes;
    Clock::time_point now = Clock::time_point{} + std::chrono::hours(1);
    int packets = 0;
    std::vector<Outgoing> unicast; ///< Sent to addresses outside the link.

    Engine& add(const std::string& host, std::uint8_t last_octet, std::vector<std::array<std::uint8_t, 16>> v6 = {}) {
        Node node{std::make_unique<Engine>(host, static_cast<std::uint32_t>(nodes.size() + 7)), {10, 0, 0, last_octet}};
        node.engine->set_interfaces({Interface{1, "eth0", {node.ip}, std::move(v6)}}, now);
        nodes.push_back(std::move(node));
        return *nodes.back().engine;
    }

    static std::string text(const std::array<std::uint8_t, 4>& ip) {
        return std::to_string(ip[0]) + "." + std::to_string(ip[1]) + "." + std::to_string(ip[2]) + "." +
               std::to_string(ip[3]);
    }

    void deliver() {
        for (bool more = true; more;) {
            more = false;
            for (std::size_t s = 0; s < nodes.size(); ++s) {
                if (!nodes[s].connected) {
                    static_cast<void>(nodes[s].engine->take_outgoing());
                    continue;
                }
                for (Outgoing& out : nodes[s].engine->take_outgoing()) {
                    more = true;
                    ++packets;
                    const transport::Address from(text(nodes[s].ip), 5353);
                    if (out.to) {
                        bool local = false;
                        for (Node& n : nodes) {
                            if (n.connected && transport::Address(text(n.ip), out.to->port()) == *out.to) {
                                n.engine->receive(out.bytes.data(), out.bytes.size(), from, 1, out.family, now);
                                local = true;
                            }
                        }
                        if (!local) {
                            unicast.push_back(out);
                        }
                        continue;
                    }
                    for (Node& n : nodes) {
                        if (n.connected) {
                            n.engine->receive(out.bytes.data(), out.bytes.size(), from, 1, out.family, now);
                        }
                    }
                }
            }
        }
    }

    void run(milliseconds duration) {
        const Clock::time_point until = now + duration;
        while (now < until) {
            now += milliseconds(10);
            for (Node& n : nodes) {
                n.engine->tick(now);
            }
            deliver();
        }
    }
};

Advertisement ad(const std::string& name, std::uint16_t port, TxtRecord txt = {{"id", "1"}}) {
    return {name, TYPE, port, std::move(txt)};
}

} // namespace

TEST_CASE("mDNS host labels") {
    CHECK(host_label("Mac-mini.local") == "Mac-mini");
    CHECK(host_label("Ruben's iPad") == "Ruben-s-iPad");
    CHECK(host_label("--x--") == "x");
    CHECK(host_label("") == "");
    CHECK(host_label(std::string(80, 'h')).size() == 63);
}

TEST_CASE("mDNS: a browser finds an advertised service") {
    Net net;
    Engine& viewer = net.add("viewer-a", 1);
    Engine& app = net.add("app", 2);
    viewer.advertise(ad("Stage left TV", 7400), net.now);
    app.browse(TYPE, net.now);
    net.run(seconds(3));

    CHECK(viewer.registered_name() == "Stage left TV");
    const auto services = app.services(net.now);
    REQUIRE(services.size() == 1);
    CHECK(services[0].name == "Stage left TV");
    CHECK(services[0].type == TYPE);
    CHECK(services[0].host == "viewer-a.local.");
    CHECK(services[0].port == 7400);
    CHECK(services[0].txt == TxtRecord{{"id", "1"}});
    REQUIRE(services[0].addresses.size() == 1);
    CHECK(services[0].addresses[0].to_string() == transport::Address("10.0.0.1", 7400).to_string());
}

TEST_CASE("mDNS: a browser that starts later asks and is answered") {
    Net net;
    Engine& viewer = net.add("viewer-a", 1);
    viewer.advertise(ad("TV", 7400), net.now);
    net.run(seconds(5));
    Engine& app = net.add("app", 2);
    app.browse(TYPE, net.now);
    net.run(seconds(1));
    CHECK(net.nodes[1].engine->services(net.now).size() == 1);
}

TEST_CASE("mDNS: a taken instance name is renamed") {
    Net net;
    net.add("viewer-a", 1).advertise(ad("TV", 1001), net.now);
    net.run(seconds(3));
    net.add("viewer-c", 3).advertise(ad("TV", 1003), net.now);
    Engine& app = net.add("app", 2);
    app.browse(TYPE, net.now);
    net.run(seconds(4));

    CHECK(net.nodes[0].engine->registered_name() == "TV");
    CHECK(net.nodes[1].engine->registered_name() == "TV (2)");
    const auto services = net.nodes[2].engine->services(net.now);
    REQUIRE(services.size() == 2);
    CHECK(services[0].name == "TV");
    CHECK(services[0].port == 1001);
    CHECK(services[1].name == "TV (2)");
    CHECK(services[1].port == 1003);
}

TEST_CASE("mDNS: a taken host name is renamed") {
    Net net;
    net.add("viewer", 1).advertise(ad("One", 1001), net.now);
    net.run(seconds(3));
    net.add("viewer", 3).advertise(ad("Two", 1003), net.now);
    Engine& app = net.add("app", 2);
    app.browse(TYPE, net.now);
    net.run(seconds(4));

    CHECK(net.nodes[0].engine->host() == "viewer");
    CHECK(net.nodes[1].engine->host() == "viewer-2");
    const auto services = net.nodes[2].engine->services(net.now);
    REQUIRE(services.size() == 2);
    CHECK(services[0].addresses.at(0).ip().find("10.0.0.1") != std::string::npos);
    CHECK(services[1].host == "viewer-2.local.");
    CHECK(services[1].addresses.at(0).ip().find("10.0.0.3") != std::string::npos);
}

TEST_CASE("mDNS: two probing for one name at once end with different names") {
    Net net;
    net.add("viewer-a", 1).advertise(ad("TV", 1001), net.now);
    net.add("viewer-c", 3).advertise(ad("TV", 1003), net.now);
    net.run(seconds(6));
    const std::string a = net.nodes[0].engine->registered_name();
    const std::string c = net.nodes[1].engine->registered_name();
    CHECK_FALSE(a.empty());
    CHECK_FALSE(c.empty());
    CHECK(a != c);
}

TEST_CASE("mDNS: a new TXT record reaches the browser") {
    Net net;
    Engine& viewer = net.add("viewer-a", 1);
    Engine& app = net.add("app", 2);
    viewer.advertise(ad("TV", 7400), net.now);
    app.browse(TYPE, net.now);
    net.run(seconds(3));
    viewer.set_txt({{"id", "1"}, {"taken", "MacBook"}}, net.now);
    net.run(milliseconds(500));
    const auto services = app.services(net.now);
    REQUIRE(services.size() == 1);
    CHECK(services[0].txt == TxtRecord{{"id", "1"}, {"taken", "MacBook"}});
}

TEST_CASE("mDNS: a withdrawn service is lost within seconds") {
    Net net;
    Engine& viewer = net.add("viewer-a", 1);
    Engine& app = net.add("app", 2);
    viewer.advertise(ad("TV", 7400), net.now);
    app.browse(TYPE, net.now);
    net.run(seconds(3));
    REQUIRE(app.services(net.now).size() == 1);
    viewer.withdraw(net.now);
    net.run(milliseconds(1100));
    CHECK(app.services(net.now).empty());
    CHECK(viewer.registered_name().empty());
}

TEST_CASE("mDNS: a service that vanishes is lost when its records expire") {
    Net net;
    Engine& viewer = net.add("viewer-a", 1);
    Engine& app = net.add("app", 2);
    viewer.advertise(ad("TV", 7400), net.now);
    app.browse(TYPE, net.now);
    net.run(seconds(3));
    net.nodes[0].connected = false; // unplugged: no goodbye
    net.run(seconds(100));
    CHECK(app.services(net.now).size() == 1);
    net.run(seconds(25)); // SRV and addresses live 120 s
    CHECK(app.services(net.now).empty());
}

TEST_CASE("mDNS: the advertiser keeps answering, so the service stays") {
    Net net;
    Engine& viewer = net.add("viewer-a", 1);
    Engine& app = net.add("app", 2);
    viewer.advertise(ad("TV", 7400), net.now);
    app.browse(TYPE, net.now);
    net.run(seconds(3));
    const int before = net.packets;
    net.run(seconds(600));
    CHECK(app.services(net.now).size() == 1);
    CHECK(net.packets - before < 60); // refreshes and backed-off queries only
}

TEST_CASE("mDNS: one-shot queries get a unicast reply") {
    Net net;
    Engine& viewer = net.add("viewer-a", 1);
    viewer.advertise(ad("TV", 7400), net.now);
    net.run(seconds(3));

    Message query;
    query.id = 77;
    query.questions.push_back({service_type_name(TYPE), type::PTR, false});
    const auto bytes = encode(query);
    const transport::Address asker("10.0.0.9", 40000);
    viewer.receive(bytes.data(), bytes.size(), asker, 1, Family::v4, net.now);
    net.run(milliseconds(200));

    REQUIRE(net.unicast.size() == 1);
    CHECK(*net.unicast[0].to == asker);
    const auto reply = decode(net.unicast[0].bytes.data(), net.unicast[0].bytes.size());
    REQUIRE(reply);
    CHECK(reply->id == 77);
    CHECK(reply->questions == query.questions);
    REQUIRE_FALSE(reply->answers.empty());
    CHECK(reply->answers[0].target == Name{"TV", "_campello-fui", "_tcp", "local"});
    for (const Record& r : reply->answers) {
        CHECK(r.ttl <= 10);
        CHECK_FALSE(r.cache_flush);
    }
}

TEST_CASE("mDNS: known answers aren't repeated") {
    Net net;
    Engine& viewer = net.add("viewer-a", 1);
    viewer.advertise(ad("TV", 7400), net.now);
    net.run(seconds(5));
    const int before = net.packets;

    Message query;
    query.questions.push_back({service_type_name(TYPE), type::PTR, false});
    Record known;
    known.name = service_type_name(TYPE);
    known.type = type::PTR;
    known.ttl = 4500;
    known.target = {"TV", "_campello-fui", "_tcp", "local"};
    query.answers.push_back(known);
    const auto bytes = encode(query);
    viewer.receive(bytes.data(), bytes.size(), transport::Address("10.0.0.9", 5353), 1, Family::v4, net.now);
    net.run(milliseconds(200));
    CHECK(net.packets == before);

    query.answers.clear();
    const auto ask = encode(query);
    viewer.receive(ask.data(), ask.size(), transport::Address("10.0.0.9", 5353), 1, Family::v4, net.now);
    net.run(milliseconds(200));
    CHECK(net.packets > before);
}

TEST_CASE("mDNS: IPv6 addresses, link-local left out") {
    Net net;
    const std::array<std::uint8_t, 16> global{0xfd, 0xea, 0x04, 0x85, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    const std::array<std::uint8_t, 16> link_local{0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0x12, 0x34, 0, 0, 0, 0, 0, 1};
    Engine& viewer = net.add("viewer-a", 1, {global, link_local});
    Engine& app = net.add("app", 2);
    viewer.advertise(ad("TV", 7400), net.now);
    app.browse(TYPE, net.now);
    net.run(seconds(3));
    const auto services = app.services(net.now);
    REQUIRE(services.size() == 1);
    REQUIRE(services[0].addresses.size() == 2);
    CHECK(services[0].addresses[1].ip() == "fdea:485::1");
}
