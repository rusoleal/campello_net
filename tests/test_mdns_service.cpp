// campello_net's own mDNS engine on the real network, in one process: what
// Windows, Android and Linux use. On Apple platforms also against the
// system's mDNSResponder, both ways.

#include "campello_net/discovery/mdns_service.hpp"
#include "campello_net/discovery/mdns_socket.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <random>
#include <thread>

using namespace systems::leal::campello_net::discovery;

namespace {

template <typename Done, typename... Pollers> bool wait_for(Done done, Pollers&... pollers) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < until) {
        (pollers.poll(), ...);
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

std::string unique_name(const std::string& base) {
    std::random_device random;
    return base + " " + std::to_string(random() % 1000000);
}

bool has(const std::vector<ServiceInfo>& services, const std::string& name) {
    for (const auto& s : services) {
        if (s.name == name) {
            return true;
        }
    }
    return false;
}

const ServiceInfo* find(const std::vector<ServiceInfo>& services, const std::string& name) {
    for (const auto& s : services) {
        if (s.name == name) {
            return &s;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("mDNS sockets: interfaces and port 5353") {
    const auto interfaces = mdns::list_interfaces();
    INFO("interfaces: " << interfaces.size());
    REQUIRE_FALSE(interfaces.empty());
    for (const auto& i : interfaces) {
        CHECK(i.index != 0);
        CHECK((!i.v4.empty() || !i.v6.empty()));
    }
    CHECK_FALSE(mdns::system_host_name().empty());

    mdns::Sockets first;
    mdns::Sockets second; // shared with others on the machine
    std::string error;
    REQUIRE(first.open(error));
    REQUIRE(second.open(error));
}

TEST_CASE("mDNS engine on the network: found, updated, lost") {
    mdns::Advertiser advertiser;
    mdns::Browser browser;
    std::string error;
    const std::string name = unique_name("campello_net engine");
    REQUIRE(advertiser.start({name, "_cnettest._tcp", 45690, {{"id", "one"}}}, error));
    REQUIRE(browser.start("_cnettest._tcp", error));

    REQUIRE(wait_for(
        [&] {
            return has(browser.services(), name);
        },
        advertiser, browser));
    CHECK(advertiser.name() == name);
    const ServiceInfo* service = find(browser.services(), name);
    REQUIRE(service != nullptr);
    CHECK(service->port == 45690);
    CHECK(service->txt == TxtRecord{{"id", "one"}});
    CHECK_FALSE(service->addresses.empty());

    advertiser.set_txt({{"id", "two"}});
    REQUIRE(wait_for(
        [&] {
            const ServiceInfo* s = find(browser.services(), name);
            return s != nullptr && s->txt == TxtRecord{{"id", "two"}};
        },
        advertiser, browser));

    advertiser.stop();
    REQUIRE(wait_for(
        [&] {
            return !has(browser.services(), name);
        },
        advertiser, browser));
}

TEST_CASE("mDNS engine on the network: a taken name is renamed") {
    mdns::Advertiser first;
    mdns::Advertiser second;
    std::string error;
    const std::string name = unique_name("campello_net twin");
    REQUIRE(first.start({name, "_cnettest._tcp", 45691, {}}, error));
    REQUIRE(wait_for(
        [&] {
            return !first.name().empty();
        },
        first));
    REQUIRE(second.start({name, "_cnettest._tcp", 45692, {}}, error));
    REQUIRE(wait_for(
        [&] {
            return !second.name().empty();
        },
        first, second));
    CHECK(first.name() == name);
    CHECK(second.name() == name + " (2)");
}

#ifdef __APPLE__
TEST_CASE("mDNS engine and mDNSResponder find each other") {
    std::string error;
    const std::string ours = unique_name("campello_net ours");
    const std::string apples = unique_name("campello_net apple");

    mdns::Advertiser engine_advertiser;
    ServiceBrowser system_browser; // dns_sd
    REQUIRE(engine_advertiser.start({ours, "_cnettest._tcp", 45693, {{"from", "engine"}}}, error));
    REQUIRE(system_browser.start("_cnettest._tcp", error));

    ServiceAdvertiser system_advertiser; // dns_sd
    mdns::Browser engine_browser;
    REQUIRE(system_advertiser.start({apples, "_cnettest._tcp", 45694, {{"from", "apple"}}}, error));
    REQUIRE(engine_browser.start("_cnettest._tcp", error));

    REQUIRE(wait_for(
        [&] {
            return has(system_browser.services(), ours) && has(engine_browser.services(), apples);
        },
        engine_advertiser, system_browser, system_advertiser, engine_browser));
    CHECK(find(system_browser.services(), ours)->txt == TxtRecord{{"from", "engine"}});
    CHECK(find(system_browser.services(), ours)->port == 45693);
    CHECK(find(engine_browser.services(), apples)->txt == TxtRecord{{"from", "apple"}});
    CHECK(find(engine_browser.services(), apples)->port == 45694);
}
#endif
