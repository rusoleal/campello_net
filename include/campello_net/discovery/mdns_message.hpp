#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

/// DNS messages as multicast DNS uses them (RFC 1035, RFC 6762): the wire
/// format of campello_net's own mDNS engine. Internal to service discovery;
/// public so it can be tested and reused.
namespace systems::leal::campello_net::discovery::mdns {

/// A domain name as its labels, so an instance name may hold dots:
/// {"Stage left TV", "_campello-fui", "_tcp", "local"}. Compared without
/// regard to ASCII case (same_name()).
using Name = std::vector<std::string>;

[[nodiscard]] bool same_name(const Name& a, const Name& b);

/// "_campello-fui._tcp" -> {"_campello-fui", "_tcp", "local"}.
[[nodiscard]] Name service_type_name(const std::string& type);

/// For logs and errors: labels joined by '.', dots inside a label as "\.".
[[nodiscard]] std::string to_string(const Name& name);

namespace type {
constexpr std::uint16_t A = 1;
constexpr std::uint16_t PTR = 12;
constexpr std::uint16_t TXT = 16;
constexpr std::uint16_t AAAA = 28;
constexpr std::uint16_t SRV = 33;
constexpr std::uint16_t NSEC = 47;
constexpr std::uint16_t ANY = 255;
} // namespace type

constexpr std::uint16_t CLASS_IN = 1;

struct Question {
    Name name;
    std::uint16_t type = type::ANY;
    /// The QU bit: the asker wants a unicast reply (RFC 6762 5.4).
    bool unicast_response = false;

    bool operator==(const Question&) const = default;
};

struct Record {
    Name name;
    std::uint16_t type = type::A;
    /// The cache-flush bit: this set of records replaces what caches hold
    /// for the name and type (RFC 6762 10.2).
    bool cache_flush = false;
    std::uint32_t ttl = 0; ///< Seconds; 0 says goodbye.

    // The data, by type:
    Name target;                            ///< PTR: the instance; SRV: the host.
    std::uint16_t priority = 0;             ///< SRV
    std::uint16_t weight = 0;               ///< SRV
    std::uint16_t port = 0;                 ///< SRV, host byte order.
    std::vector<std::uint8_t> txt;          ///< TXT, as on the wire (encode_txt()).
    std::array<std::uint8_t, 16> address{}; ///< A: the first 4 bytes; AAAA: all 16.
    /// NSEC: the types that exist for the name (RFC 6762 6.1), `target` its
    /// next name (the name itself, in mDNS).
    std::vector<std::uint16_t> types;
    std::vector<std::uint8_t> data; ///< Any other type: its data as it came.

    bool operator==(const Record&) const = default;
};

struct Message {
    std::uint16_t id = 0; ///< 0 in multicast messages.
    bool response = false;
    bool authoritative = false;
    bool truncated = false; ///< More known answers follow (RFC 6762 7.2).
    std::vector<Question> questions;
    std::vector<Record> answers;
    std::vector<Record> authorities; ///< Proposed records while probing.
    std::vector<Record> additionals;

    bool operator==(const Message&) const = default;
};

/// The message's wire form, names compressed. Labels over 63 bytes and names
/// over 255 are cut to fit.
[[nodiscard]] std::vector<std::uint8_t> encode(const Message& message);

/// Reads a message. Nothing for a malformed one (truncated, a label too
/// long, compression pointing forward or in a loop, data overrunning its
/// record); records of unknown classes are kept like the rest.
[[nodiscard]] std::optional<Message> decode(const std::uint8_t* data, std::size_t size);

} // namespace systems::leal::campello_net::discovery::mdns
