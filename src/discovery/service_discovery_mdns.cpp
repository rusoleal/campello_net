// Service discovery on Windows, Android and Linux: campello_net's own mDNS
// engine (mdns_service.hpp).

#include "campello_net/discovery/mdns_service.hpp"
#include "campello_net/discovery/service_discovery.hpp"

namespace systems::leal::campello_net::discovery {

struct ServiceAdvertiser::Impl {
    mdns::Advertiser advertiser;
};

ServiceAdvertiser::ServiceAdvertiser() : impl_(std::make_unique<Impl>()) {}
ServiceAdvertiser::~ServiceAdvertiser() = default;
ServiceAdvertiser::ServiceAdvertiser(ServiceAdvertiser&&) noexcept = default;
ServiceAdvertiser& ServiceAdvertiser::operator=(ServiceAdvertiser&&) noexcept = default;

bool ServiceAdvertiser::start(const Advertisement& ad, std::string& error) {
    return impl_->advertiser.start(ad, error);
}

void ServiceAdvertiser::stop() {
    impl_->advertiser.stop();
}

bool ServiceAdvertiser::is_running() const noexcept {
    return impl_->advertiser.is_running();
}

void ServiceAdvertiser::set_txt(TxtRecord txt) {
    impl_->advertiser.set_txt(std::move(txt));
}

const std::string& ServiceAdvertiser::name() const noexcept {
    return impl_->advertiser.name();
}

void ServiceAdvertiser::on_registered(std::function<void(const std::string&)> callback) {
    impl_->advertiser.on_registered(std::move(callback));
}

void ServiceAdvertiser::on_error(std::function<void(const std::string&)> callback) {
    impl_->advertiser.on_error(std::move(callback));
}

void ServiceAdvertiser::poll() {
    impl_->advertiser.poll();
}

struct ServiceBrowser::Impl {
    mdns::Browser browser;
};

ServiceBrowser::ServiceBrowser() : impl_(std::make_unique<Impl>()) {}
ServiceBrowser::~ServiceBrowser() = default;
ServiceBrowser::ServiceBrowser(ServiceBrowser&&) noexcept = default;
ServiceBrowser& ServiceBrowser::operator=(ServiceBrowser&&) noexcept = default;

bool ServiceBrowser::start(const std::string& type, std::string& error) {
    return impl_->browser.start(type, error);
}

void ServiceBrowser::stop() {
    impl_->browser.stop();
}

bool ServiceBrowser::is_running() const noexcept {
    return impl_->browser.is_running();
}

void ServiceBrowser::on_found(std::function<void(const ServiceInfo&)> callback) {
    impl_->browser.on_found(std::move(callback));
}

void ServiceBrowser::on_updated(std::function<void(const ServiceInfo&)> callback) {
    impl_->browser.on_updated(std::move(callback));
}

void ServiceBrowser::on_lost(std::function<void(const ServiceInfo&)> callback) {
    impl_->browser.on_lost(std::move(callback));
}

void ServiceBrowser::on_error(std::function<void(const std::string&)> callback) {
    impl_->browser.on_error(std::move(callback));
}

const std::vector<ServiceInfo>& ServiceBrowser::services() const noexcept {
    return impl_->browser.services();
}

void ServiceBrowser::poll() {
    impl_->browser.poll();
}

} // namespace systems::leal::campello_net::discovery
