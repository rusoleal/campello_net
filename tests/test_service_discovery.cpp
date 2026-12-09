#include "campello_net/discovery/service_discovery.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <random>
#include <thread>

using namespace systems::leal::campello_net::discovery;

namespace {

std::vector<std::uint8_t> bytes(const std::string& text) {
    return {text.begin(), text.end()};
}

/// Polls until `done` or `seconds` pass.
template <typename Done> bool wait_for(Done done, ServiceAdvertiser& a, ServiceBrowser& b, int seconds = 10) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (std::chrono::steady_clock::now() < until) {
        a.poll();
        b.poll();
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

/// A name nobody else on the network has.
std::string unique_name(const std::string& base) {
    std::random_device random;
    return base + " " + std::to_string(random() % 1000000);
}

bool supported() {
#ifdef __APPLE__
    return true;
#else
    return false;
#endif
}

} // namespace

TEST_CASE("Service types follow RFC 6335") {
    CHECK(is_valid_service_type("_campello-fui._tcp"));
    CHECK(is_valid_service_type("_googlecast._tcp"));
    CHECK(is_valid_service_type("_osc._udp"));
    CHECK(is_valid_service_type("_a1._tcp"));

    CHECK_FALSE(is_valid_service_type(""));
    CHECK_FALSE(is_valid_service_type("campello._tcp"));
    CHECK_FALSE(is_valid_service_type("_campello._sctp"));
    CHECK_FALSE(is_valid_service_type("_campello"));
    CHECK_FALSE(is_valid_service_type("_._tcp"));
    CHECK_FALSE(is_valid_service_type("_123._tcp"));
    CHECK_FALSE(is_valid_service_type("_-fui._tcp"));
    CHECK_FALSE(is_valid_service_type("_fui-._tcp"));
    CHECK_FALSE(is_valid_service_type("_campello--fui._tcp"));
    CHECK_FALSE(is_valid_service_type("_campello_fui._tcp"));
    CHECK_FALSE(is_valid_service_type("_sixteen-letters1._tcp"));
}

TEST_CASE("TXT records encode as length-prefixed strings") {
    std::vector<std::uint8_t> out;
    std::string error;

    REQUIRE(encode_txt({{"id", "42"}, {"flag", ""}}, out, error));
    std::vector<std::uint8_t> expected{4};
    for (const auto b : bytes("flag")) {
        expected.push_back(b);
    }
    expected.push_back(5);
    for (const auto b : bytes("id=42")) {
        expected.push_back(b);
    }
    CHECK(out == expected);

    REQUIRE(encode_txt({}, out, error));
    CHECK(out == std::vector<std::uint8_t>{0});

    CHECK_FALSE(encode_txt({{"", "x"}}, out, error));
    CHECK_FALSE(encode_txt({{"a=b", "x"}}, out, error));
    CHECK_FALSE(encode_txt({{"tab\t", "x"}}, out, error));
    CHECK_FALSE(encode_txt({{"k", std::string(254, 'v')}}, out, error));
    CHECK(error.find("255") != std::string::npos);
    CHECK(encode_txt({{"k", std::string(253, 'v')}}, out, error));
}

TEST_CASE("TXT records decode case-insensitively, first key wins") {
    std::vector<std::uint8_t> wire{0};
    for (const std::string entry : {"ID=1", "id=2", "Bare", "=nokey", "url=a=b"}) {
        wire.push_back(static_cast<std::uint8_t>(entry.size()));
        for (const auto b : bytes(entry)) {
            wire.push_back(b);
        }
    }
    wire.push_back(9); // truncated last entry
    wire.push_back('x');

    const TxtRecord txt = decode_txt(wire.data(), wire.size());
    CHECK(txt == TxtRecord{{"id", "1"}, {"bare", ""}, {"url", "a=b"}});
    CHECK(decode_txt(nullptr, 0).empty());

    std::vector<std::uint8_t> round;
    std::string error;
    const TxtRecord original{{"id", "fui:3f2a"}, {"name", "Stage left TV"}, {"proto", "1"}};
    REQUIRE(encode_txt(original, round, error));
    CHECK(decode_txt(round.data(), round.size()) == original);
}

TEST_CASE("Advertising refuses bad advertisements") {
    ServiceAdvertiser advertiser;
    std::string error;
    CHECK_FALSE(advertiser.start({"Name", "not a type", 1234, {}}, error));
    CHECK_FALSE(error.empty());
    CHECK_FALSE(advertiser.start({std::string(64, 'n'), "_cnettest._tcp", 1234, {}}, error));
    CHECK_FALSE(advertiser.start({"Name", "_cnettest._tcp", 1234, {{"", "x"}}}, error));
    CHECK_FALSE(advertiser.is_running());

    ServiceBrowser browser;
    CHECK_FALSE(browser.start("_bad", error));
    CHECK_FALSE(browser.is_running());
}

TEST_CASE("A browser finds, updates and loses an advertised service") {
    ServiceAdvertiser advertiser;
    ServiceBrowser browser;
    std::string error;
    const std::string name = unique_name("campello_net test");
    const bool advertising = advertiser.start({name, "_cnettest._tcp", 45678, {{"id", "one"}}}, error);
    if (!supported()) {
        CHECK_FALSE(advertising);
        CHECK(error == "service discovery isn't available on this platform yet");
        SKIP("no service discovery backend on this platform yet");
    }
    REQUIRE(advertising);
    std::string registered;
    advertiser.on_registered([&](const std::string& n) {
        registered = n;
    });

    std::vector<ServiceInfo> found;
    std::vector<ServiceInfo> updated;
    std::vector<ServiceInfo> lost;
    browser.on_found([&](const ServiceInfo& s) {
        if (s.name == name) {
            found.push_back(s);
        }
    });
    browser.on_updated([&](const ServiceInfo& s) {
        if (s.name == name) {
            updated.push_back(s);
        }
    });
    browser.on_lost([&](const ServiceInfo& s) {
        if (s.name == name) {
            lost.push_back(s);
        }
    });
    REQUIRE(browser.start("_cnettest._tcp", error));

    REQUIRE(wait_for(
        [&] {
            return !found.empty();
        },
        advertiser, browser));
    CHECK(registered == name);
    CHECK(advertiser.name() == name);
    const ServiceInfo& service = found.front();
    CHECK(service.type == "_cnettest._tcp");
    CHECK(service.port == 45678);
    CHECK(service.txt == TxtRecord{{"id", "one"}});
    CHECK_FALSE(service.host.empty());
    REQUIRE_FALSE(service.addresses.empty());
    for (const auto& address : service.addresses) {
        CHECK(address.port() == 45678);
    }
    bool listed = false;
    for (const auto& s : browser.services()) {
        listed = listed || s.name == name;
    }
    CHECK(listed);

    advertiser.set_txt({{"id", "two"}, {"taken", "MacBook"}});
    REQUIRE(wait_for(
        [&] {
            return !updated.empty() && updated.back().txt == TxtRecord{{"id", "two"}, {"taken", "MacBook"}};
        },
        advertiser, browser));

    advertiser.stop();
    REQUIRE(wait_for(
        [&] {
            return !lost.empty();
        },
        advertiser, browser));
    CHECK(lost.front().name == name);
    for (const auto& s : browser.services()) {
        CHECK(s.name != name);
    }
}

TEST_CASE("Stopping from a callback is safe") {
    if (!supported()) {
        SKIP("no service discovery backend on this platform yet");
    }
    ServiceAdvertiser advertiser;
    ServiceBrowser browser;
    std::string error;
    const std::string name = unique_name("campello_net stop");
    REQUIRE(advertiser.start({name, "_cnettest._tcp", 45681, {}}, error));
    bool stopped = false;
    browser.on_found([&](const ServiceInfo& s) {
        if (s.name == name) {
            browser.stop();
            stopped = true;
        }
    });
    REQUIRE(browser.start("_cnettest._tcp", error));
    REQUIRE(wait_for(
        [&] {
            return stopped;
        },
        advertiser, browser));
    CHECK_FALSE(browser.is_running());
    CHECK(browser.services().empty());
}
