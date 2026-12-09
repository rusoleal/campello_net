#include "campello_net/discovery/mdns_service.hpp"

#include "campello_net/discovery/mdns_engine.hpp"
#include "campello_net/discovery/mdns_socket.hpp"
#include "multicast_lock.hpp"

#include <map>
#include <random>

namespace systems::leal::campello_net::discovery::mdns {

namespace {

constexpr std::chrono::seconds RESCAN{5}; // interfaces come and go

std::uint32_t seed() {
    std::random_device random;
    return random();
}

/// This host's mDNS name: the system's, unless it has none worth having
/// (Android's is "localhost", the same on every device): then
/// "campello-" and 6 random hex digits. A clash is renamed either way.
std::string own_host_label(std::uint32_t random) {
    std::string label = host_label(system_host_name());
    if (label.empty() || label == "localhost") {
        static const char* digits = "0123456789abcdef";
        label = "campello-";
        for (int i = 0; i < 6; ++i) {
            label += digits[(random >> (4 * i)) & 0xF];
        }
    }
    return label;
}

/// The engine and its sockets, pumped by poll().
struct Link {
    Sockets sockets;
    std::unique_ptr<Engine> engine;
    /// Android: phones on Wi-Fi drop incoming multicast without it.
    std::unique_ptr<MulticastHold> hold;
    Clock::time_point next_scan{};

    bool open(std::string& error) {
        hold = std::make_unique<MulticastHold>();
        if (!sockets.open(error)) {
            hold.reset();
            return false;
        }
        engine = std::make_unique<Engine>(own_host_label(seed()), seed());
        scan(Clock::now());
        return true;
    }

    void scan(Clock::time_point now) {
        const std::vector<Interface> interfaces = list_interfaces();
        sockets.join(interfaces);
        engine->set_interfaces(interfaces, now);
        next_scan = now + RESCAN;
    }

    void flush() {
        for (const Outgoing& out : engine->take_outgoing()) {
            sockets.send(out, engine->interfaces());
        }
    }

    void pump() {
        const Clock::time_point now = Clock::now();
        if (now >= next_scan) {
            scan(now);
        }
        for (const Received& r : sockets.receive()) {
            engine->receive(r.bytes.data(), r.bytes.size(), r.from, r.interface, r.family, now);
        }
        engine->tick(now);
        flush();
    }

    void close() {
        sockets.close();
        engine.reset();
        hold.reset();
    }
};

} // namespace

bool check_advertisement(const Advertisement& ad, std::string& error) {
    if (!is_valid_service_type(ad.type)) {
        error = "\"" + ad.type + "\" isn't a service type (\"_name._tcp\" or \"_name._udp\")";
        return false;
    }
    if (ad.name.size() > 63) {
        error = "the service name is over 63 bytes";
        return false;
    }
    std::vector<std::uint8_t> txt;
    return encode_txt(ad.txt, txt, error);
}

// ── Advertiser ───────────────────────────────────────────────────────────────

struct Advertiser::Impl {
    Link link;
    std::string name;
    std::function<void(const std::string&)> registered_callback;
    std::function<void(const std::string&)> error_callback;

    void stop() {
        if (link.engine) {
            link.engine->withdraw(Clock::now());
            link.flush();
        }
        link.close();
        name.clear();
    }
};

Advertiser::Advertiser() : impl_(std::make_unique<Impl>()) {}

Advertiser::~Advertiser() {
    if (impl_) {
        impl_->stop();
    }
}

Advertiser::Advertiser(Advertiser&&) noexcept = default;

Advertiser& Advertiser::operator=(Advertiser&& other) noexcept {
    if (this != &other) {
        if (impl_) {
            impl_->stop();
        }
        impl_ = std::move(other.impl_);
    }
    return *this;
}

bool Advertiser::start(const Advertisement& ad, std::string& error) {
    stop();
    if (!check_advertisement(ad, error) || !impl_->link.open(error)) {
        return false;
    }
    impl_->link.engine->advertise(ad, Clock::now());
    return true;
}

void Advertiser::stop() {
    impl_->stop();
}

bool Advertiser::is_running() const noexcept {
    return impl_->link.engine != nullptr;
}

void Advertiser::set_txt(TxtRecord txt) {
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!encode_txt(txt, bytes, error)) {
        if (impl_->error_callback) {
            impl_->error_callback(error);
        }
        return;
    }
    if (impl_->link.engine) {
        impl_->link.engine->set_txt(std::move(txt), Clock::now());
    }
}

const std::string& Advertiser::name() const noexcept {
    return impl_->name;
}

void Advertiser::on_registered(std::function<void(const std::string&)> callback) {
    impl_->registered_callback = std::move(callback);
}

void Advertiser::on_error(std::function<void(const std::string&)> callback) {
    impl_->error_callback = std::move(callback);
}

void Advertiser::poll() {
    Impl& self = *impl_;
    if (!self.link.engine) {
        return;
    }
    self.link.pump();
    const std::string& registered = self.link.engine->registered_name();
    if (!registered.empty() && registered != self.name) {
        self.name = registered;
        if (self.registered_callback) {
            const std::string told = self.name;
            self.registered_callback(told);
        }
    }
}

// ── Browser ──────────────────────────────────────────────────────────────────

struct Browser::Impl {
    Link link;
    std::vector<ServiceInfo> services;
    std::map<std::string, ServiceInfo> told;
    std::function<void(const ServiceInfo&)> found_callback;
    std::function<void(const ServiceInfo&)> updated_callback;
    std::function<void(const ServiceInfo&)> lost_callback;
    std::function<void(const std::string&)> error_callback;

    void stop() {
        link.close();
        services.clear();
        told.clear();
    }
};

Browser::Browser() : impl_(std::make_unique<Impl>()) {}

Browser::~Browser() = default;

Browser::Browser(Browser&&) noexcept = default;

Browser& Browser::operator=(Browser&&) noexcept = default;

bool Browser::start(const std::string& type, std::string& error) {
    stop();
    if (!is_valid_service_type(type)) {
        error = "\"" + type + "\" isn't a service type (\"_name._tcp\" or \"_name._udp\")";
        return false;
    }
    if (!impl_->link.open(error)) {
        return false;
    }
    impl_->link.engine->browse(type, Clock::now());
    return true;
}

void Browser::stop() {
    impl_->stop();
}

bool Browser::is_running() const noexcept {
    return impl_->link.engine != nullptr;
}

void Browser::on_found(std::function<void(const ServiceInfo&)> callback) {
    impl_->found_callback = std::move(callback);
}

void Browser::on_updated(std::function<void(const ServiceInfo&)> callback) {
    impl_->updated_callback = std::move(callback);
}

void Browser::on_lost(std::function<void(const ServiceInfo&)> callback) {
    impl_->lost_callback = std::move(callback);
}

void Browser::on_error(std::function<void(const std::string&)> callback) {
    impl_->error_callback = std::move(callback);
}

const std::vector<ServiceInfo>& Browser::services() const noexcept {
    return impl_->services;
}

void Browser::poll() {
    Impl& self = *impl_;
    if (!self.link.engine) {
        return;
    }
    self.link.pump();

    // Work out what to tell, then tell it: a callback may stop us.
    enum class Kind { found, updated, lost };
    std::vector<std::pair<Kind, ServiceInfo>> events;
    std::map<std::string, ServiceInfo> now;
    for (ServiceInfo& info : self.link.engine->services(Clock::now())) {
        std::string name = info.name;
        now.emplace(std::move(name), std::move(info));
    }
    for (const auto& [name, info] : self.told) {
        if (now.count(name) == 0) {
            events.emplace_back(Kind::lost, info);
        }
    }
    for (const auto& [name, info] : now) {
        const auto before = self.told.find(name);
        if (before == self.told.end()) {
            events.emplace_back(Kind::found, info);
        } else if (before->second != info) {
            events.emplace_back(Kind::updated, info);
        }
    }
    if (events.empty()) {
        return;
    }
    self.told = std::move(now);
    self.services.clear();
    for (const auto& [name, info] : self.told) {
        self.services.push_back(info);
    }
    const auto found = self.found_callback;
    const auto updated = self.updated_callback;
    const auto lost = self.lost_callback;
    for (const auto& [kind, info] : events) {
        const auto& callback = kind == Kind::found ? found : kind == Kind::updated ? updated : lost;
        if (callback) {
            callback(info);
        }
    }
}

} // namespace systems::leal::campello_net::discovery::mdns
