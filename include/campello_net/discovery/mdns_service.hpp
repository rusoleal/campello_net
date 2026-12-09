#pragma once

#include "campello_net/discovery/service_discovery.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

/// ServiceAdvertiser and ServiceBrowser over campello_net's own mDNS engine
/// (mdns_engine.hpp) and sockets (mdns_socket.hpp): what those classes use
/// on Windows, Android and Linux. Built everywhere but the web, so the engine
/// can be tested against the system's mDNS on Apple platforms too. Same
/// contract as ServiceAdvertiser and ServiceBrowser.
namespace systems::leal::campello_net::discovery::mdns {

class Advertiser {
public:
    Advertiser();
    ~Advertiser();
    Advertiser(Advertiser&&) noexcept;
    Advertiser& operator=(Advertiser&&) noexcept;
    Advertiser(const Advertiser&) = delete;
    Advertiser& operator=(const Advertiser&) = delete;

    bool start(const Advertisement& ad, std::string& error);
    void stop();
    [[nodiscard]] bool is_running() const noexcept;
    void set_txt(TxtRecord txt);
    [[nodiscard]] const std::string& name() const noexcept;
    void on_registered(std::function<void(const std::string& name)> callback);
    void on_error(std::function<void(const std::string& error)> callback);
    void poll();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class Browser {
public:
    Browser();
    ~Browser();
    Browser(Browser&&) noexcept;
    Browser& operator=(Browser&&) noexcept;
    Browser(const Browser&) = delete;
    Browser& operator=(const Browser&) = delete;

    bool start(const std::string& type, std::string& error);
    void stop();
    [[nodiscard]] bool is_running() const noexcept;
    void on_found(std::function<void(const ServiceInfo&)> callback);
    void on_updated(std::function<void(const ServiceInfo&)> callback);
    void on_lost(std::function<void(const ServiceInfo&)> callback);
    void on_error(std::function<void(const std::string& error)> callback);
    [[nodiscard]] const std::vector<ServiceInfo>& services() const noexcept;
    void poll();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Checks an advertisement as both backends do: false, and why in `error`.
bool check_advertisement(const Advertisement& ad, std::string& error);

} // namespace systems::leal::campello_net::discovery::mdns
