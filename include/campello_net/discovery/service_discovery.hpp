#pragma once

#include "campello_net/transport/address.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace systems::leal::campello_net::discovery {

/// DNS-SD service discovery over multicast DNS (RFC 6762, RFC 6763), in the
/// "local." domain. See SERVICE_DISCOVERY_PROPOSAL.md.
///
/// Poll-based, like the rest of campello_net: callbacks fire inside `poll()`,
/// on the caller's thread, never on another one.
///
/// Backends: the system's dns_sd on macOS and iOS; campello_net's own mDNS
/// engine on Windows, Android and Linux (mdns_service.hpp). Not built for
/// Emscripten. On Android, phones on Wi-Fi drop incoming multicast unless a
/// multicast lock is held: give campello_net the Java VM
/// (android/java_vm.hpp) and it holds one while discovery runs.
///
/// iOS apps need `NSLocalNetworkUsageDescription` and, in `NSBonjourServices`,
/// every type they advertise or browse; macOS 15 asks for local network
/// access too.

/// A TXT record: keys are case-insensitive (lower-case after decoding). An
/// empty value is written as a bare key ("boolean attribute", RFC 6763 6.4).
using TxtRecord = std::map<std::string, std::string>;

/// A service found on the network.
struct ServiceInfo {
    std::string name;       ///< Instance name, UTF-8: "Stage left TV".
    std::string type;       ///< "_campello-fui._tcp"
    std::string host;       ///< "stage-left-tv.local."
    std::uint16_t port = 0; ///< Host byte order.
    /// Its addresses, with `port`: IPv4 first, then IPv6. Link-local IPv6
    /// (fe80::/10) is left out: Address can't carry the interface yet.
    std::vector<transport::Address> addresses;
    TxtRecord txt;

    bool operator==(const ServiceInfo&) const = default;
};

/// What to publish.
struct Advertisement {
    /// Wanted instance name (at most 63 bytes UTF-8); renamed on conflict.
    /// Empty: the device's name.
    std::string name;
    std::string type; ///< "_campello-fui._tcp": see is_valid_service_type().
    std::uint16_t port = 0;
    TxtRecord txt;
};

/// True for "_<name>._tcp" or "_<name>._udp", where <name> is 1 to 15
/// letters, digits and hyphens, with at least one letter, and no hyphen at
/// either end (RFC 6335 5.1).
[[nodiscard]] bool is_valid_service_type(const std::string& type);

/// The TXT record's wire form: length-prefixed "key=value" strings, keys in
/// order. An empty record is one empty string (a single zero byte). False,
/// and why in `error`, for an empty key, a key with '=' or a byte outside
/// printable ASCII, or an entry over 255 bytes.
bool encode_txt(const TxtRecord& txt, std::vector<std::uint8_t>& out, std::string& error);

/// Reads a TXT record's wire form. Keys are lower-cased; the first of a
/// repeated key wins; empty strings and entries with no key are skipped; a
/// truncated last entry is dropped.
[[nodiscard]] TxtRecord decode_txt(const std::uint8_t* data, std::size_t size);

/// Publishes one service on every interface while it runs.
class ServiceAdvertiser {
public:
    ServiceAdvertiser();
    ~ServiceAdvertiser(); ///< Withdraws the service.
    ServiceAdvertiser(ServiceAdvertiser&&) noexcept;
    ServiceAdvertiser& operator=(ServiceAdvertiser&&) noexcept;
    ServiceAdvertiser(const ServiceAdvertiser&) = delete;
    ServiceAdvertiser& operator=(const ServiceAdvertiser&) = delete;

    /// Starts publishing (stopping first). False, and why in `error`, if the
    /// advertisement is invalid or the platform has no service.
    bool start(const Advertisement& ad, std::string& error);
    void stop();
    [[nodiscard]] bool is_running() const noexcept;

    /// Replaces the TXT record, now if running. An invalid record is
    /// reported through on_error() and leaves the old one.
    void set_txt(TxtRecord txt);

    /// The name in use: the wanted one, or "Name (2)" after a conflict.
    /// Empty until registration finishes.
    [[nodiscard]] const std::string& name() const noexcept;

    void on_registered(std::function<void(const std::string& name)> callback);
    /// Asynchronous failures; the advertiser has stopped when it's called.
    void on_error(std::function<void(const std::string& error)> callback);

    /// Call regularly (every frame or every 100 ms).
    void poll();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Watches the network for services of one type.
class ServiceBrowser {
public:
    ServiceBrowser();
    ~ServiceBrowser();
    ServiceBrowser(ServiceBrowser&&) noexcept;
    ServiceBrowser& operator=(ServiceBrowser&&) noexcept;
    ServiceBrowser(const ServiceBrowser&) = delete;
    ServiceBrowser& operator=(const ServiceBrowser&) = delete;

    /// Starts browsing for `type` (stopping first; services() empties).
    bool start(const std::string& type, std::string& error);
    void stop();
    [[nodiscard]] bool is_running() const noexcept;

    /// A service is found once resolved: host, port, TXT and at least one
    /// address are known. Callers never resolve by hand.
    void on_found(std::function<void(const ServiceInfo&)> callback);
    /// Its TXT, host, port or addresses changed.
    void on_updated(std::function<void(const ServiceInfo&)> callback);
    /// It said goodbye or its records expired: as it was last seen.
    void on_lost(std::function<void(const ServiceInfo&)> callback);
    /// Asynchronous failures; the browser has stopped when it's called.
    void on_error(std::function<void(const std::string& error)> callback);

    /// The services found and not lost, by name.
    [[nodiscard]] const std::vector<ServiceInfo>& services() const noexcept;

    /// Call regularly (every frame or every 100 ms).
    void poll();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace systems::leal::campello_net::discovery
