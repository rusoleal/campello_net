// Service discovery where there's no backend yet (Windows, Android, Linux):
// start() fails and says so. See SERVICE_DISCOVERY_PROPOSAL.md, "Order".

#include "campello_net/discovery/service_discovery.hpp"

namespace systems::leal::campello_net::discovery {

namespace {

const char* const UNSUPPORTED = "service discovery isn't available on this platform yet";

} // namespace

struct ServiceAdvertiser::Impl {
    std::string name;
};

ServiceAdvertiser::ServiceAdvertiser() : impl_(std::make_unique<Impl>()) {}
ServiceAdvertiser::~ServiceAdvertiser() = default;
ServiceAdvertiser::ServiceAdvertiser(ServiceAdvertiser&&) noexcept = default;
ServiceAdvertiser& ServiceAdvertiser::operator=(ServiceAdvertiser&&) noexcept = default;

bool ServiceAdvertiser::start(const Advertisement&, std::string& error) {
    error = UNSUPPORTED;
    return false;
}

void ServiceAdvertiser::stop() {}

bool ServiceAdvertiser::is_running() const noexcept {
    return false;
}

void ServiceAdvertiser::set_txt(TxtRecord) {}

const std::string& ServiceAdvertiser::name() const noexcept {
    return impl_->name;
}

void ServiceAdvertiser::on_registered(std::function<void(const std::string&)>) {}
void ServiceAdvertiser::on_error(std::function<void(const std::string&)>) {}
void ServiceAdvertiser::poll() {}

struct ServiceBrowser::Impl {
    std::vector<ServiceInfo> services;
};

ServiceBrowser::ServiceBrowser() : impl_(std::make_unique<Impl>()) {}
ServiceBrowser::~ServiceBrowser() = default;
ServiceBrowser::ServiceBrowser(ServiceBrowser&&) noexcept = default;
ServiceBrowser& ServiceBrowser::operator=(ServiceBrowser&&) noexcept = default;

bool ServiceBrowser::start(const std::string&, std::string& error) {
    error = UNSUPPORTED;
    return false;
}

void ServiceBrowser::stop() {}

bool ServiceBrowser::is_running() const noexcept {
    return false;
}

void ServiceBrowser::on_found(std::function<void(const ServiceInfo&)>) {}
void ServiceBrowser::on_updated(std::function<void(const ServiceInfo&)>) {}
void ServiceBrowser::on_lost(std::function<void(const ServiceInfo&)>) {}
void ServiceBrowser::on_error(std::function<void(const std::string&)>) {}

const std::vector<ServiceInfo>& ServiceBrowser::services() const noexcept {
    return impl_->services;
}

void ServiceBrowser::poll() {}

} // namespace systems::leal::campello_net::discovery
