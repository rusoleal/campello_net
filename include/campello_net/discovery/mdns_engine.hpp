#pragma once

#include "campello_net/discovery/mdns_message.hpp"
#include "campello_net/discovery/service_discovery.hpp"
#include "campello_net/transport/address.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

/// campello_net's own mDNS engine (RFC 6762 / 6763): the service discovery
/// backend on Windows, Android and Linux. No sockets here: it takes the
/// packets that arrived and the time, and says what to send, so it can be
/// tested with a fake network and a fake clock (mdns_socket.hpp moves the
/// packets for real).
namespace systems::leal::campello_net::discovery::mdns {

using Clock = std::chrono::steady_clock;

enum class Family { v4, v6 };

/// A network interface the engine works on.
struct Interface {
    std::uint32_t index = 0; ///< The system's interface index.
    std::string name;        ///< "eth0", for logs.
    std::vector<std::array<std::uint8_t, 4>> v4;
    std::vector<std::array<std::uint8_t, 16>> v6;

    bool operator==(const Interface&) const = default;
};

/// A packet to send: to the mDNS group on `interface` (`to` empty), or to `to`.
struct Outgoing {
    std::vector<std::uint8_t> bytes;
    std::uint32_t interface = 0;
    Family family = Family::v4;
    std::optional<transport::Address> to;
};

/// "Mac-mini.local" -> "Mac-mini": the host name's first label, letters,
/// digits and hyphens only; empty if nothing is left.
[[nodiscard]] std::string host_label(const std::string& host_name);

/// One service advertised and one type browsed (either or both).
class Engine {
public:
    /// `host`: the label of the host name to claim ("viewer-1" ->
    /// viewer-1.local), renamed "viewer-1-2" on conflict. `seed` for the
    /// random delays.
    Engine(std::string host, std::uint32_t seed);

    void set_interfaces(std::vector<Interface> interfaces, Clock::time_point now);
    [[nodiscard]] const std::vector<Interface>& interfaces() const noexcept {
        return interfaces_;
    }

    /// A packet that arrived on `interface` from `from`.
    void receive(const std::uint8_t* data, std::size_t size, const transport::Address& from, std::uint32_t interface,
                 Family family, Clock::time_point now);

    /// Sends what's due: probes, announcements, delayed answers, queries.
    void tick(Clock::time_point now);

    /// What to send, in order; empties the queue.
    [[nodiscard]] std::vector<Outgoing> take_outgoing();

    // ── Advertising ──────────────────────────────────────────────────────────

    /// Starts claiming the name: probing, then announcing. An empty name is
    /// the host's. The advertisement must be valid (ServiceAdvertiser checks).
    void advertise(const Advertisement& ad, Clock::time_point now);
    /// Says goodbye (TTL 0) if it had announced, and stops.
    void withdraw(Clock::time_point now);
    /// Replaces the TXT record and announces it.
    void set_txt(TxtRecord txt, Clock::time_point now);
    /// The instance name once probing succeeded; empty before.
    [[nodiscard]] const std::string& registered_name() const noexcept {
        return registered_;
    }
    [[nodiscard]] bool advertising() const noexcept {
        return phase_ != Phase::idle;
    }
    [[nodiscard]] const std::string& host() const noexcept {
        return host_;
    }

    // ── Browsing ─────────────────────────────────────────────────────────────

    void browse(const std::string& type, Clock::time_point now);
    void stop_browsing();
    /// The services of the browsed type whose PTR, SRV, TXT and at least one
    /// address are in the cache and alive, by name.
    [[nodiscard]] std::vector<ServiceInfo> services(Clock::time_point now) const;

private:
    enum class Phase { idle, probing, announcing, registered };

    struct Cached {
        Record record;
        Clock::time_point received;
        Clock::time_point expires;
        std::uint32_t ttl = 0; ///< As received, for known answers and refreshes.
        int refreshes = 0;     ///< Refresh queries sent (at 80% and 90% of its life).
    };

    struct Pending {
        Clock::time_point when;
        Outgoing packet;
    };

    // Advertising
    std::string host_;
    std::string host_base_;
    int host_renames_ = 0;
    Advertisement ad_;
    std::string instance_;
    std::string instance_base_;
    int instance_renames_ = 0;
    std::string registered_;
    Phase phase_ = Phase::idle;
    int probes_sent_ = 0;
    int announcements_sent_ = 0;
    Clock::time_point next_step_{};
    std::map<std::string, Clock::time_point> last_multicast_; // record key + interface -> when

    // Browsing
    std::string browse_type_;
    Name browse_name_;
    Clock::time_point next_browse_{};
    std::chrono::milliseconds browse_interval_{1000};
    std::map<std::string, std::pair<Clock::time_point, std::chrono::milliseconds>>
        asked_; // name+type -> next, interval
    std::vector<Cached> cache_;

    std::vector<Interface> interfaces_;
    std::vector<Outgoing> outgoing_;
    std::vector<Pending> pending_;
    std::mt19937 random_;

    [[nodiscard]] Name instance_name() const;
    [[nodiscard]] Name host_name() const;
    [[nodiscard]] Record ptr_record() const;
    [[nodiscard]] Record services_record() const;
    [[nodiscard]] Record srv_record() const;
    [[nodiscard]] Record txt_record() const;
    [[nodiscard]] std::vector<Record> address_records(const Interface& interface) const;
    [[nodiscard]] std::vector<Record> all_address_records() const;
    [[nodiscard]] std::vector<Record> unique_records(const Interface& interface) const;

    /// To every interface, its own address records in place of any for the
    /// host; `goodbye`: every TTL 0.
    void send_multicast(const Message& message, Clock::time_point now, bool remember, bool goodbye);
    void send_on(const Interface& interface, Family family, const Message& message);
    void start_probing(Clock::time_point now, std::chrono::milliseconds delay);
    void rename(Clock::time_point now);
    void step_advertising(Clock::time_point now);
    void announce(Clock::time_point now);
    void answer(const Message& query, const transport::Address& from, std::uint32_t interface, Family family,
                Clock::time_point now);
    [[nodiscard]] bool conflicts(const Message& message) const;
    [[nodiscard]] bool loses_tiebreak(const Message& probe) const;

    void cache(const Message& response, Clock::time_point now);
    void step_browsing(Clock::time_point now);
    void ask(const Name& name, std::uint16_t type, Clock::time_point now, std::vector<Question>& questions);
    [[nodiscard]] const Interface* find_interface(std::uint32_t index) const;
    std::chrono::milliseconds random_ms(int from, int to);
};

} // namespace systems::leal::campello_net::discovery::mdns
