// Service discovery on macOS and iOS: the system's dns_sd (mDNSResponder).
//
// Each advertiser and browser owns one connection to the daemon
// (DNSServiceCreateConnection); its browse, resolve and address queries share
// it (kDNSServiceFlagsShareConnection), so poll() watches one socket.
// dns_sd calls back inside DNSServiceProcessResult, which only poll() calls:
// the callbacks record what changed, and poll() tells the caller afterwards,
// so a caller may stop or destroy us from its own callback.

#include "campello_net/discovery/service_discovery.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <dns_sd.h>
#include <netinet/in.h>
#include <poll.h>
#include <set>
#include <sys/socket.h>

namespace systems::leal::campello_net::discovery {

namespace {

const char* const LOCAL_DOMAIN = "local.";

std::string describe(DNSServiceErrorType error) {
    switch (error) {
    case kDNSServiceErr_ServiceNotRunning:
        return "the mDNS service isn't running";
    case kDNSServiceErr_NoAuth:
    case kDNSServiceErr_PolicyDenied:
        return "local network access was denied";
    case kDNSServiceErr_BadParam:
        return "a bad parameter";
    case kDNSServiceErr_NameConflict:
        return "the name is taken";
    default:
        return "dns_sd error " + std::to_string(error);
    }
}

/// Runs every result waiting on `connection`'s socket. False, and why in
/// `error`, if the connection broke.
bool drain(DNSServiceRef connection, std::string& error) {
    const int fd = DNSServiceRefSockFD(connection);
    if (fd < 0) {
        error = "the mDNS connection is closed";
        return false;
    }
    for (;;) {
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, 0) <= 0 || (p.revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
            return true;
        }
        const DNSServiceErrorType result = DNSServiceProcessResult(connection);
        if (result != kDNSServiceErr_NoError) {
            error = describe(result);
            return false;
        }
    }
}

std::string ip_of(const sockaddr* address) {
    char text[INET6_ADDRSTRLEN] = {};
    if (address->sa_family == AF_INET) {
        const auto* v4 = reinterpret_cast<const sockaddr_in*>(address);
        inet_ntop(AF_INET, &v4->sin_addr, text, sizeof(text));
        return text;
    }
    if (address->sa_family == AF_INET6) {
        const auto* v6 = reinterpret_cast<const sockaddr_in6*>(address);
        if (IN6_IS_ADDR_LINKLOCAL(&v6->sin6_addr)) {
            return {}; // Address can't carry the interface yet.
        }
        inet_ntop(AF_INET6, &v6->sin6_addr, text, sizeof(text));
        return text;
    }
    return {};
}

} // namespace

// ── Advertiser ───────────────────────────────────────────────────────────────

struct ServiceAdvertiser::Impl {
    DNSServiceRef connection = nullptr;
    DNSServiceRef registration = nullptr;
    Advertisement ad;
    std::string name;

    std::function<void(const std::string&)> registered_callback;
    std::function<void(const std::string&)> error_callback;

    // Recorded by dns_sd's callback, told in poll().
    bool registered_now = false;
    std::string failed;

    void close() {
        if (connection != nullptr) {
            DNSServiceRefDeallocate(connection); // Deallocates `registration` too.
        }
        connection = nullptr;
        registration = nullptr;
        name.clear();
    }

    static void DNSSD_API on_register(DNSServiceRef, DNSServiceFlags flags, DNSServiceErrorType error, const char* name,
                                      const char*, const char*, void* context) {
        auto* self = static_cast<Impl*>(context);
        if (error != kDNSServiceErr_NoError) {
            self->failed = describe(error);
            return;
        }
        if ((flags & kDNSServiceFlagsAdd) != 0 && name != nullptr) {
            self->name = name;
            self->registered_now = true;
        }
    }
};

ServiceAdvertiser::ServiceAdvertiser() : impl_(std::make_unique<Impl>()) {}

ServiceAdvertiser::~ServiceAdvertiser() {
    if (impl_) {
        impl_->close();
    }
}

ServiceAdvertiser::ServiceAdvertiser(ServiceAdvertiser&&) noexcept = default;

ServiceAdvertiser& ServiceAdvertiser::operator=(ServiceAdvertiser&& other) noexcept {
    if (this != &other) {
        if (impl_) {
            impl_->close();
        }
        impl_ = std::move(other.impl_);
    }
    return *this;
}

bool ServiceAdvertiser::start(const Advertisement& ad, std::string& error) {
    stop();
    if (!is_valid_service_type(ad.type)) {
        error = "\"" + ad.type + "\" isn't a service type (\"_name._tcp\" or \"_name._udp\")";
        return false;
    }
    if (ad.name.size() > 63) {
        error = "the service name is over 63 bytes";
        return false;
    }
    std::vector<std::uint8_t> txt;
    if (!encode_txt(ad.txt, txt, error)) {
        return false;
    }
    DNSServiceErrorType result = DNSServiceCreateConnection(&impl_->connection);
    if (result != kDNSServiceErr_NoError) {
        impl_->connection = nullptr;
        error = describe(result);
        return false;
    }
    impl_->registration = impl_->connection;
    result = DNSServiceRegister(&impl_->registration, kDNSServiceFlagsShareConnection, kDNSServiceInterfaceIndexAny,
                                ad.name.c_str(), ad.type.c_str(), LOCAL_DOMAIN, nullptr, htons(ad.port),
                                static_cast<std::uint16_t>(txt.size()), txt.data(), &Impl::on_register, impl_.get());
    if (result != kDNSServiceErr_NoError) {
        impl_->registration = nullptr;
        impl_->close();
        error = describe(result);
        return false;
    }
    impl_->ad = ad;
    impl_->registered_now = false;
    impl_->failed.clear();
    return true;
}

void ServiceAdvertiser::stop() {
    impl_->close();
}

bool ServiceAdvertiser::is_running() const noexcept {
    return impl_->connection != nullptr;
}

void ServiceAdvertiser::set_txt(TxtRecord txt) {
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!encode_txt(txt, bytes, error)) {
        if (impl_->error_callback) {
            impl_->error_callback(error);
        }
        return;
    }
    impl_->ad.txt = std::move(txt);
    if (impl_->registration == nullptr) {
        return;
    }
    const DNSServiceErrorType result = DNSServiceUpdateRecord(
        impl_->registration, nullptr, 0, static_cast<std::uint16_t>(bytes.size()), bytes.data(), 0);
    if (result != kDNSServiceErr_NoError && impl_->error_callback) {
        impl_->error_callback("couldn't update the TXT record: " + describe(result));
    }
}

const std::string& ServiceAdvertiser::name() const noexcept {
    return impl_->name;
}

void ServiceAdvertiser::on_registered(std::function<void(const std::string&)> callback) {
    impl_->registered_callback = std::move(callback);
}

void ServiceAdvertiser::on_error(std::function<void(const std::string&)> callback) {
    impl_->error_callback = std::move(callback);
}

void ServiceAdvertiser::poll() {
    Impl& self = *impl_;
    if (self.connection == nullptr) {
        return;
    }
    std::string error;
    if (!drain(self.connection, error)) {
        self.failed = error;
    }
    if (!self.failed.empty()) {
        const std::string failed = self.failed;
        self.failed.clear();
        self.close();
        if (self.error_callback) {
            self.error_callback(failed);
        }
        return;
    }
    if (self.registered_now) {
        self.registered_now = false;
        if (self.registered_callback) {
            const std::string name = self.name;
            self.registered_callback(name);
        }
    }
}

// ── Browser ──────────────────────────────────────────────────────────────────

namespace {

/// One instance name being followed. Resolved on one of the interfaces it was
/// seen on, its host's addresses looked up on all of them (the interface it
/// was resolved on may not carry them: a VPN or bridge); dropped when it's
/// gone from every interface.
struct Instance {
    struct Browser* owner = nullptr;
    std::string name;
    std::string type;
    std::string domain;
    std::set<std::uint32_t> interfaces;
    std::uint32_t resolved_on = 0;
    DNSServiceRef resolve = nullptr;
    DNSServiceRef addresses = nullptr;

    bool resolved = false; // host, port and TXT known.
    std::string host;
    std::uint16_t port = 0;
    TxtRecord txt;
    std::set<std::string> ips;

    bool reported = false; // on_found told.
    bool changed = false;  // something to tell since.
    bool dead = false;     // callbacks still queued for it are ignored.
};

struct Browser {
    DNSServiceRef connection = nullptr;
    DNSServiceRef browse = nullptr;
    std::string type;
    std::map<std::string, std::unique_ptr<Instance>> instances;
    std::vector<std::unique_ptr<Instance>> dropped; // freed after dns_sd returns.
    std::string failed;

    ServiceInfo info_of(const Instance& instance) const {
        ServiceInfo info;
        info.name = instance.name;
        info.type = type;
        info.host = instance.host;
        info.port = instance.port;
        info.txt = instance.txt;
        std::vector<std::string> v4;
        std::vector<std::string> v6;
        for (const std::string& ip : instance.ips) {
            (ip.find(':') == std::string::npos ? v4 : v6).push_back(ip);
        }
        for (const auto* list : {&v4, &v6}) {
            for (const std::string& ip : *list) {
                transport::Address address(ip, instance.port);
                if (address.is_valid()) {
                    info.addresses.push_back(address);
                }
            }
        }
        return info;
    }

    static void stop_queries(Instance& instance) {
        if (instance.resolve != nullptr) {
            DNSServiceRefDeallocate(instance.resolve);
        }
        if (instance.addresses != nullptr) {
            DNSServiceRefDeallocate(instance.addresses);
        }
        instance.resolve = nullptr;
        instance.addresses = nullptr;
    }

    void resolve(Instance& instance, std::uint32_t interface_index) {
        stop_queries(instance);
        instance.resolved_on = interface_index;
        instance.resolve = connection;
        const DNSServiceErrorType result = DNSServiceResolve(
            &instance.resolve, kDNSServiceFlagsShareConnection, interface_index, instance.name.c_str(),
            instance.type.c_str(), instance.domain.c_str(), &Browser::on_resolve, &instance);
        if (result != kDNSServiceErr_NoError) {
            instance.resolve = nullptr;
            failed = "couldn't resolve \"" + instance.name + "\": " + describe(result);
        }
    }

    void look_up(Instance& instance) {
        if (instance.addresses != nullptr) {
            DNSServiceRefDeallocate(instance.addresses);
        }
        instance.ips.clear();
        instance.addresses = connection;
        const DNSServiceErrorType result =
            DNSServiceGetAddrInfo(&instance.addresses, kDNSServiceFlagsShareConnection, kDNSServiceInterfaceIndexAny,
                                  kDNSServiceProtocol_IPv4 | kDNSServiceProtocol_IPv6, instance.host.c_str(),
                                  &Browser::on_address, &instance);
        if (result != kDNSServiceErr_NoError) {
            instance.addresses = nullptr;
            failed = "couldn't look up " + instance.host + ": " + describe(result);
        }
    }

    void close() {
        for (auto& [name, instance] : instances) {
            instance->dead = true;
            dropped.push_back(std::move(instance));
        }
        instances.clear();
        if (connection != nullptr) {
            DNSServiceRefDeallocate(connection); // And every query sharing it.
        }
        for (auto& instance : dropped) {
            instance->resolve = nullptr;
            instance->addresses = nullptr;
        }
        dropped.clear();
        connection = nullptr;
        browse = nullptr;
    }

    static void DNSSD_API on_browse(DNSServiceRef, DNSServiceFlags flags, std::uint32_t interface_index,
                                    DNSServiceErrorType error, const char* name, const char* type, const char* domain,
                                    void* context) {
        auto* self = static_cast<Browser*>(context);
        if (error != kDNSServiceErr_NoError) {
            self->failed = describe(error);
            return;
        }
        if (name == nullptr || type == nullptr || domain == nullptr) {
            return;
        }
        auto found = self->instances.find(name);
        if ((flags & kDNSServiceFlagsAdd) != 0) {
            if (found == self->instances.end()) {
                auto instance = std::make_unique<Instance>();
                instance->owner = self;
                instance->name = name;
                instance->type = type;
                instance->domain = domain;
                found = self->instances.emplace(name, std::move(instance)).first;
            }
            Instance& instance = *found->second;
            instance.interfaces.insert(interface_index);
            if (instance.resolve == nullptr) {
                self->resolve(instance, interface_index);
            }
            return;
        }
        if (found == self->instances.end()) {
            return;
        }
        Instance& instance = *found->second;
        instance.interfaces.erase(interface_index);
        if (instance.interfaces.empty()) {
            stop_queries(instance);
            instance.dead = true;
            self->dropped.push_back(std::move(found->second));
            self->instances.erase(found);
        } else if (instance.resolved_on == interface_index) {
            self->resolve(instance, *instance.interfaces.begin());
        }
    }

    static void DNSSD_API on_resolve(DNSServiceRef, DNSServiceFlags, std::uint32_t, DNSServiceErrorType error,
                                     const char*, const char* host, std::uint16_t port, std::uint16_t txt_size,
                                     const unsigned char* txt, void* context) {
        auto* instance = static_cast<Instance*>(context);
        if (instance->dead || error != kDNSServiceErr_NoError || host == nullptr) {
            return;
        }
        Browser& self = *instance->owner;
        const std::uint16_t new_port = ntohs(port);
        TxtRecord new_txt = decode_txt(txt, txt_size);
        const bool new_host = instance->host != host;
        if (!instance->resolved || new_host || instance->port != new_port || instance->txt != new_txt) {
            instance->changed = true;
        }
        instance->resolved = true;
        instance->host = host;
        instance->port = new_port;
        instance->txt = std::move(new_txt);
        if (new_host || instance->addresses == nullptr) {
            self.look_up(*instance);
        }
    }

    static void DNSSD_API on_address(DNSServiceRef, DNSServiceFlags flags, std::uint32_t, DNSServiceErrorType error,
                                     const char*, const sockaddr* address, std::uint32_t, void* context) {
        auto* instance = static_cast<Instance*>(context);
        if (instance->dead || error != kDNSServiceErr_NoError || address == nullptr) {
            return; // NoSuchRecord: no address of that family.
        }
        const std::string ip = ip_of(address);
        if (ip.empty()) {
            return;
        }
        const bool changed =
            (flags & kDNSServiceFlagsAdd) != 0 ? instance->ips.insert(ip).second : instance->ips.erase(ip) > 0;
        instance->changed = instance->changed || changed;
    }
};

} // namespace

struct ServiceBrowser::Impl {
    Browser browser;
    std::vector<ServiceInfo> services;
    std::map<std::string, ServiceInfo> told; // by name: what on_found / on_updated last said.

    std::function<void(const ServiceInfo&)> found_callback;
    std::function<void(const ServiceInfo&)> updated_callback;
    std::function<void(const ServiceInfo&)> lost_callback;
    std::function<void(const std::string&)> error_callback;

    void close() {
        browser.close();
        services.clear();
        told.clear();
    }
};

ServiceBrowser::ServiceBrowser() : impl_(std::make_unique<Impl>()) {}

ServiceBrowser::~ServiceBrowser() {
    if (impl_) {
        impl_->close();
    }
}

ServiceBrowser::ServiceBrowser(ServiceBrowser&&) noexcept = default;

ServiceBrowser& ServiceBrowser::operator=(ServiceBrowser&& other) noexcept {
    if (this != &other) {
        if (impl_) {
            impl_->close();
        }
        impl_ = std::move(other.impl_);
    }
    return *this;
}

bool ServiceBrowser::start(const std::string& type, std::string& error) {
    stop();
    if (!is_valid_service_type(type)) {
        error = "\"" + type + "\" isn't a service type (\"_name._tcp\" or \"_name._udp\")";
        return false;
    }
    Browser& browser = impl_->browser;
    DNSServiceErrorType result = DNSServiceCreateConnection(&browser.connection);
    if (result != kDNSServiceErr_NoError) {
        browser.connection = nullptr;
        error = describe(result);
        return false;
    }
    browser.type = type;
    browser.failed.clear();
    browser.browse = browser.connection;
    result = DNSServiceBrowse(&browser.browse, kDNSServiceFlagsShareConnection, kDNSServiceInterfaceIndexAny,
                              type.c_str(), LOCAL_DOMAIN, &Browser::on_browse, &browser);
    if (result != kDNSServiceErr_NoError) {
        browser.browse = nullptr;
        browser.close();
        error = describe(result);
        return false;
    }
    return true;
}

void ServiceBrowser::stop() {
    impl_->close();
}

bool ServiceBrowser::is_running() const noexcept {
    return impl_->browser.connection != nullptr;
}

void ServiceBrowser::on_found(std::function<void(const ServiceInfo&)> callback) {
    impl_->found_callback = std::move(callback);
}

void ServiceBrowser::on_updated(std::function<void(const ServiceInfo&)> callback) {
    impl_->updated_callback = std::move(callback);
}

void ServiceBrowser::on_lost(std::function<void(const ServiceInfo&)> callback) {
    impl_->lost_callback = std::move(callback);
}

void ServiceBrowser::on_error(std::function<void(const std::string&)> callback) {
    impl_->error_callback = std::move(callback);
}

const std::vector<ServiceInfo>& ServiceBrowser::services() const noexcept {
    return impl_->services;
}

void ServiceBrowser::poll() {
    Impl& self = *impl_;
    Browser& browser = self.browser;
    if (browser.connection == nullptr) {
        return;
    }
    std::string error;
    if (!drain(browser.connection, error)) {
        browser.failed = error;
    }
    browser.dropped.clear(); // dns_sd is done with them.

    if (!browser.failed.empty()) {
        const std::string failed = browser.failed;
        self.close();
        if (self.error_callback) {
            self.error_callback(failed);
        }
        return;
    }

    // Work out what to tell, then tell it: a callback may stop us.
    struct Event {
        enum class Kind { found, updated, lost } kind;
        ServiceInfo info;
    };
    std::vector<Event> events;
    for (auto it = self.told.begin(); it != self.told.end();) {
        if (browser.instances.count(it->first) == 0) {
            events.push_back({Event::Kind::lost, std::move(it->second)});
            it = self.told.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& [name, instance] : browser.instances) {
        if (!instance->changed || !instance->resolved || instance->ips.empty()) {
            continue;
        }
        instance->changed = false;
        ServiceInfo info = browser.info_of(*instance);
        const auto told = self.told.find(name);
        if (told == self.told.end()) {
            self.told.emplace(name, info);
            events.push_back({Event::Kind::found, std::move(info)});
        } else if (told->second != info) {
            told->second = info;
            events.push_back({Event::Kind::updated, std::move(info)});
        }
    }
    if (events.empty()) {
        return;
    }
    self.services.clear();
    for (const auto& [name, info] : self.told) {
        self.services.push_back(info);
    }

    const auto found = self.found_callback;
    const auto updated = self.updated_callback;
    const auto lost = self.lost_callback;
    for (const Event& event : events) {
        const auto& callback = event.kind == Event::Kind::found     ? found
                               : event.kind == Event::Kind::updated ? updated
                                                                    : lost;
        if (callback) {
            callback(event.info);
        }
    }
}

} // namespace systems::leal::campello_net::discovery
