#include "campello_net/discovery/mdns_engine.hpp"

#include <algorithm>
#include <set>

namespace systems::leal::campello_net::discovery::mdns {

namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;

constexpr std::uint16_t PORT = 5353;
constexpr std::uint32_t TTL_HOST = 120;   // SRV and addresses (RFC 6762 10)
constexpr std::uint32_t TTL_OTHER = 4500; // PTR and TXT
constexpr std::size_t CACHE_LIMIT = 1000;

const Name SERVICES = {"_services", "_dns-sd", "_udp", "local"};

char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

void put_name(std::vector<std::uint8_t>& out, const Name& name) {
    for (const std::string& label : name) {
        out.push_back(static_cast<std::uint8_t>(label.size()));
        for (const char c : label) {
            out.push_back(static_cast<std::uint8_t>(lower(c)));
        }
    }
    out.push_back(0);
}

std::string name_key(const Name& name) {
    std::vector<std::uint8_t> bytes;
    put_name(bytes, name);
    return {bytes.begin(), bytes.end()};
}

/// A record's data in canonical form (names lower-case, uncompressed), for
/// comparing records and breaking probe ties (RFC 6762 8.2).
std::vector<std::uint8_t> rdata(const Record& r) {
    std::vector<std::uint8_t> out;
    switch (r.type) {
    case type::A:
        out.assign(r.address.begin(), r.address.begin() + 4);
        break;
    case type::AAAA:
        out.assign(r.address.begin(), r.address.end());
        break;
    case type::PTR:
        put_name(out, r.target);
        break;
    case type::SRV:
        for (const std::uint16_t v : {r.priority, r.weight, r.port}) {
            out.push_back(static_cast<std::uint8_t>(v >> 8));
            out.push_back(static_cast<std::uint8_t>(v & 0xff));
        }
        put_name(out, r.target);
        break;
    case type::TXT:
        out = r.txt.empty() ? std::vector<std::uint8_t>{0} : r.txt;
        break;
    case type::NSEC:
        put_name(out, r.target);
        for (const std::uint16_t t : r.types) {
            out.push_back(static_cast<std::uint8_t>(t >> 8));
            out.push_back(static_cast<std::uint8_t>(t & 0xff));
        }
        break;
    default:
        out = r.data;
        break;
    }
    return out;
}

bool same_data(const Record& a, const Record& b) {
    return a.type == b.type && rdata(a) == rdata(b);
}

std::string record_key(const Record& r) {
    const auto data = rdata(r);
    return name_key(r.name) + static_cast<char>(r.type >> 8) + static_cast<char>(r.type & 0xff) +
           std::string(data.begin(), data.end());
}

bool link_local_v6(const std::array<std::uint8_t, 16>& a) {
    return a[0] == 0xfe && (a[1] & 0xc0) == 0x80;
}

std::string v4_text(const std::uint8_t* a) {
    return std::to_string(a[0]) + "." + std::to_string(a[1]) + "." + std::to_string(a[2]) + "." + std::to_string(a[3]);
}

/// RFC 5952: lower-case hex, the longest run of two or more zero groups as "::".
std::string v6_text(const std::array<std::uint8_t, 16>& a) {
    std::array<unsigned, 8> groups{};
    for (std::size_t i = 0; i < 8; ++i) {
        groups[i] = static_cast<unsigned>((a[2 * i] << 8) | a[2 * i + 1]);
    }
    int best = -1;
    int best_length = 1;
    for (int i = 0; i < 8;) {
        if (groups[static_cast<std::size_t>(i)] != 0) {
            ++i;
            continue;
        }
        int j = i;
        while (j < 8 && groups[static_cast<std::size_t>(j)] == 0) {
            ++j;
        }
        if (j - i > best_length) {
            best = i;
            best_length = j - i;
        }
        i = j;
    }
    static const char* const HEX = "0123456789abcdef";
    std::string out;
    for (int i = 0; i < 8; ++i) {
        if (i == best) {
            out += "::";
            i += best_length - 1;
            continue;
        }
        if (!out.empty() && out.back() != ':') {
            out += ':';
        }
        const unsigned g = groups[static_cast<std::size_t>(i)];
        bool started = false;
        for (int shift = 12; shift >= 0; shift -= 4) {
            const unsigned digit = (g >> shift) & 0xf;
            if (digit != 0 || started || shift == 0) {
                out += HEX[digit];
                started = true;
            }
        }
    }
    return out;
}

Name joined(const std::string& first, const Name& rest) {
    Name name{first};
    name.insert(name.end(), rest.begin(), rest.end());
    return name;
}

} // namespace

std::string host_label(const std::string& host_name) {
    std::string label;
    for (const char c : host_name.substr(0, host_name.find('.'))) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (ok) {
            label += c;
        } else if (!label.empty() && label.back() != '-') {
            label += '-';
        }
    }
    while (!label.empty() && label.back() == '-') {
        label.pop_back();
    }
    return label.substr(0, 63);
}

Engine::Engine(std::string host, std::uint32_t seed)
    : host_(host.empty() ? "campello" : host), host_base_(host_), random_(seed) {}

milliseconds Engine::random_ms(int from, int to) {
    return milliseconds(std::uniform_int_distribution<int>(from, to)(random_));
}

const Interface* Engine::find_interface(std::uint32_t index) const {
    for (const Interface& i : interfaces_) {
        if (i.index == index) {
            return &i;
        }
    }
    return nullptr;
}

void Engine::set_interfaces(std::vector<Interface> interfaces, Clock::time_point now) {
    if (interfaces == interfaces_) {
        return;
    }
    interfaces_ = std::move(interfaces);
    if (phase_ == Phase::registered || phase_ == Phase::announcing) {
        phase_ = Phase::announcing;
        announcements_sent_ = 0;
        next_step_ = now;
    }
    if (!browse_type_.empty()) {
        next_browse_ = now;
        browse_interval_ = milliseconds(1000);
    }
}

std::vector<Outgoing> Engine::take_outgoing() {
    std::vector<Outgoing> out;
    out.swap(outgoing_);
    return out;
}

// ── Records ──────────────────────────────────────────────────────────────────

Name Engine::instance_name() const {
    return joined(instance_, service_type_name(ad_.type));
}

Name Engine::host_name() const {
    return {host_, "local"};
}

Record Engine::ptr_record() const {
    Record r;
    r.name = service_type_name(ad_.type);
    r.type = type::PTR;
    r.ttl = TTL_OTHER;
    r.target = instance_name();
    return r;
}

Record Engine::services_record() const {
    Record r;
    r.name = SERVICES;
    r.type = type::PTR;
    r.ttl = TTL_OTHER;
    r.target = service_type_name(ad_.type);
    return r;
}

Record Engine::srv_record() const {
    Record r;
    r.name = instance_name();
    r.type = type::SRV;
    r.cache_flush = true;
    r.ttl = TTL_HOST;
    r.port = ad_.port;
    r.target = host_name();
    return r;
}

Record Engine::txt_record() const {
    Record r;
    r.name = instance_name();
    r.type = type::TXT;
    r.cache_flush = true;
    r.ttl = TTL_OTHER;
    std::string error;
    if (!encode_txt(ad_.txt, r.txt, error)) {
        r.txt = {0};
    }
    return r;
}

std::vector<Record> Engine::address_records(const Interface& interface) const {
    std::vector<Record> out;
    Record r;
    r.name = host_name();
    r.cache_flush = true;
    r.ttl = TTL_HOST;
    r.type = type::A;
    for (const auto& a : interface.v4) {
        r.address = {};
        std::copy(a.begin(), a.end(), r.address.begin());
        out.push_back(r);
    }
    r.type = type::AAAA;
    for (const auto& a : interface.v6) {
        r.address = a;
        out.push_back(r);
    }
    return out;
}

std::vector<Record> Engine::all_address_records() const {
    std::vector<Record> out;
    for (const Interface& i : interfaces_) {
        for (Record& r : address_records(i)) {
            out.push_back(std::move(r));
        }
    }
    return out;
}

std::vector<Record> Engine::unique_records(const Interface& interface) const {
    std::vector<Record> out{srv_record(), txt_record()};
    for (Record& r : address_records(interface)) {
        out.push_back(std::move(r));
    }
    return out;
}

// ── Sending ──────────────────────────────────────────────────────────────────

void Engine::send_on(const Interface& interface, Family family, const Message& message) {
    Outgoing out;
    out.bytes = encode(message);
    out.interface = interface.index;
    out.family = family;
    outgoing_.push_back(std::move(out));
}

void Engine::send_multicast(const Message& message, Clock::time_point now, bool remember, bool goodbye) {
    for (const Interface& i : interfaces_) {
        Message m = message;
        // Address records are the interface's own.
        for (auto* section : {&m.answers, &m.authorities, &m.additionals}) {
            std::vector<Record> kept;
            bool addresses = false;
            for (Record& r : *section) {
                if ((r.type == type::A || r.type == type::AAAA) && same_name(r.name, host_name())) {
                    addresses = true;
                } else {
                    kept.push_back(std::move(r));
                }
            }
            if (addresses) {
                for (Record& r : address_records(i)) {
                    kept.push_back(std::move(r));
                }
            }
            *section = std::move(kept);
            if (goodbye) {
                for (Record& r : *section) {
                    r.ttl = 0;
                }
            }
        }
        if (remember) {
            for (const Record& r : m.answers) {
                last_multicast_[record_key(r) + std::to_string(i.index)] = now;
            }
        }
        if (!i.v4.empty()) {
            send_on(i, Family::v4, m);
        }
        if (!i.v6.empty()) {
            send_on(i, Family::v6, m);
        }
    }
}

// ── Advertising ──────────────────────────────────────────────────────────────

void Engine::advertise(const Advertisement& ad, Clock::time_point now) {
    ad_ = ad;
    instance_base_ = ad.name.empty() ? host_ : ad.name.substr(0, 63);
    instance_ = instance_base_;
    instance_renames_ = 0;
    host_renames_ = 0;
    host_ = host_base_;
    registered_.clear();
    start_probing(now, random_ms(0, 250));
}

void Engine::start_probing(Clock::time_point now, milliseconds delay) {
    phase_ = Phase::probing;
    probes_sent_ = 0;
    registered_.clear();
    next_step_ = now + delay;
    pending_.clear();
}

void Engine::rename(Clock::time_point now) {
    const int renames = instance_renames_ + host_renames_;
    // RFC 6762 8.1: after 15 conflicts in a row, wait 5 seconds.
    start_probing(now, renames > 15 ? milliseconds(5000) : random_ms(0, 250));
}

void Engine::withdraw(Clock::time_point now) {
    if (phase_ == Phase::announcing || phase_ == Phase::registered) {
        Message m;
        m.response = true;
        m.authoritative = true;
        // Not the address records: other services of this process or host
        // may share the host name.
        m.answers = {ptr_record(), srv_record(), txt_record()};
        send_multicast(m, now, false, true);
    }
    phase_ = Phase::idle;
    registered_.clear();
    pending_.clear();
}

void Engine::set_txt(TxtRecord txt, Clock::time_point now) {
    ad_.txt = std::move(txt);
    if (phase_ == Phase::announcing || phase_ == Phase::registered) {
        phase_ = Phase::announcing;
        announcements_sent_ = 0;
        next_step_ = now;
    }
}

void Engine::announce(Clock::time_point now) {
    Message m;
    m.response = true;
    m.authoritative = true;
    m.answers = {ptr_record(), services_record(), srv_record(), txt_record()};
    Record address;
    address.name = host_name();
    address.type = type::A;
    m.answers.push_back(address); // expanded per interface
    send_multicast(m, now, true, false);
    registered_ = instance_;
    ++announcements_sent_;
    if (announcements_sent_ < 2) {
        phase_ = Phase::announcing;
        next_step_ = now + milliseconds(1000);
    } else {
        phase_ = Phase::registered;
    }
}

void Engine::step_advertising(Clock::time_point now) {
    if (phase_ == Phase::idle || phase_ == Phase::registered || now < next_step_) {
        return;
    }
    if (phase_ == Phase::announcing) {
        announce(now);
        return;
    }
    if (probes_sent_ < 3) {
        for (const Interface& i : interfaces_) {
            Message m;
            m.questions.push_back({instance_name(), type::ANY, false});
            m.questions.push_back({host_name(), type::ANY, false});
            m.authorities = unique_records(i);
            if (!i.v4.empty()) {
                send_on(i, Family::v4, m);
            }
            if (!i.v6.empty()) {
                send_on(i, Family::v6, m);
            }
        }
        ++probes_sent_;
        next_step_ = now + milliseconds(250);
        return;
    }
    phase_ = Phase::announcing;
    announcements_sent_ = 0;
    announce(now);
}

bool Engine::conflicts(const Message& message) const {
    const Name instance = instance_name();
    const Name host = host_name();
    const Record srv = srv_record();
    const std::vector<Record> addresses = all_address_records();
    for (const auto* section : {&message.answers, &message.additionals}) {
        for (const Record& r : *section) {
            if (r.ttl == 0) {
                continue;
            }
            // SRV alone tells another owner apart (TXT changes, and a copy of
            // an old announcement of ours may still be on its way).
            if (r.type == type::SRV && same_name(r.name, instance) && !same_data(r, srv)) {
                return true;
            }
            if ((r.type == type::A || r.type == type::AAAA) && same_name(r.name, host)) {
                const bool ours = std::any_of(addresses.begin(), addresses.end(), [&](const Record& a) {
                    return same_data(a, r);
                });
                if (!ours) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool Engine::loses_tiebreak(const Message& probe) const {
    const Name instance = instance_name();
    const Name host = host_name();
    std::vector<Record> ours{srv_record(), txt_record()};
    for (Record& r : all_address_records()) {
        ours.push_back(std::move(r));
    }
    for (const Name& name : {instance, host}) {
        std::vector<std::pair<std::uint16_t, std::vector<std::uint8_t>>> theirs_set;
        std::vector<std::pair<std::uint16_t, std::vector<std::uint8_t>>> ours_set;
        for (const Record& r : probe.authorities) {
            if (same_name(r.name, name)) {
                theirs_set.emplace_back(r.type, rdata(r));
            }
        }
        if (theirs_set.empty()) {
            continue;
        }
        for (const Record& r : ours) {
            if (same_name(r.name, name)) {
                ours_set.emplace_back(r.type, rdata(r));
            }
        }
        // Their records all ours: our own probe, or the same host's.
        const bool all_ours = std::all_of(theirs_set.begin(), theirs_set.end(), [&](const auto& t) {
            return std::find(ours_set.begin(), ours_set.end(), t) != ours_set.end();
        });
        if (all_ours) {
            continue;
        }
        std::sort(theirs_set.begin(), theirs_set.end());
        std::sort(ours_set.begin(), ours_set.end());
        if (ours_set < theirs_set) {
            return true; // The lexicographically later data wins (RFC 6762 8.2).
        }
    }
    return false;
}

void Engine::answer(const Message& query, const transport::Address& from, std::uint32_t interface, Family family,
                    Clock::time_point now) {
    const bool legacy = from.port() != PORT;
    const Interface* in = find_interface(interface);
    if (in == nullptr) {
        return;
    }
    const Name type_name = service_type_name(ad_.type);
    const Name instance = instance_name();
    const Name host = host_name();
    std::vector<Record> answers;
    std::vector<Record> additionals;
    bool shared = false;
    const std::vector<Record> addresses = address_records(*in);
    for (const Question& q : query.questions) {
        const bool any = q.type == type::ANY;
        if (same_name(q.name, type_name) && (any || q.type == type::PTR)) {
            answers.push_back(ptr_record());
            additionals.push_back(srv_record());
            additionals.push_back(txt_record());
            additionals.insert(additionals.end(), addresses.begin(), addresses.end());
            shared = true;
        }
        if (same_name(q.name, SERVICES) && (any || q.type == type::PTR)) {
            answers.push_back(services_record());
            shared = true;
        }
        if (same_name(q.name, instance)) {
            if (any || q.type == type::SRV) {
                answers.push_back(srv_record());
                additionals.insert(additionals.end(), addresses.begin(), addresses.end());
            }
            if (any || q.type == type::TXT) {
                answers.push_back(txt_record());
            }
        }
        if (same_name(q.name, host)) {
            bool has_asked = false;
            for (const Record& a : addresses) {
                if (any || q.type == a.type) {
                    answers.push_back(a);
                    has_asked = true;
                }
            }
            if (!has_asked && (q.type == type::A || q.type == type::AAAA)) {
                Record nsec;
                nsec.name = host;
                nsec.type = type::NSEC;
                nsec.cache_flush = true;
                nsec.ttl = TTL_HOST;
                nsec.target = host;
                if (!in->v4.empty()) {
                    nsec.types.push_back(type::A);
                }
                if (!in->v6.empty()) {
                    nsec.types.push_back(type::AAAA);
                }
                additionals.push_back(nsec);
            }
        }
    }

    // Known answers the asker already holds (RFC 6762 7.1), duplicates, and,
    // for multicast, what went out on this interface just now (6.).
    const milliseconds gap = query.authorities.empty() ? milliseconds(1000) : milliseconds(250);
    std::set<std::string> seen;
    std::vector<Record> kept;
    for (Record& r : answers) {
        const std::string key = record_key(r);
        const bool known = std::any_of(query.answers.begin(), query.answers.end(), [&](const Record& k) {
            return same_name(k.name, r.name) && same_data(k, r) && k.ttl >= r.ttl / 2;
        });
        if (known || !seen.insert(key).second) {
            continue;
        }
        if (!legacy) {
            const auto last = last_multicast_.find(key + std::to_string(interface));
            if (last != last_multicast_.end() && now - last->second < gap) {
                continue;
            }
        }
        kept.push_back(std::move(r));
    }
    if (kept.empty()) {
        return;
    }
    std::vector<Record> extra;
    for (Record& r : additionals) {
        if (seen.insert(record_key(r)).second) {
            extra.push_back(std::move(r));
        }
    }

    Message m;
    m.response = true;
    m.authoritative = true;
    m.answers = std::move(kept);
    m.additionals = std::move(extra);
    Outgoing out;
    out.interface = interface;
    out.family = family;
    if (legacy) {
        // A one-shot resolver (RFC 6762 6.7): our reply is its only answer.
        m.id = query.id;
        m.questions = query.questions;
        for (auto* section : {&m.answers, &m.additionals}) {
            for (Record& r : *section) {
                r.ttl = std::min<std::uint32_t>(r.ttl, 10);
                r.cache_flush = false;
            }
        }
        out.to = from;
    } else {
        for (const Record& r : m.answers) {
            last_multicast_[record_key(r) + std::to_string(interface)] = now;
        }
    }
    out.bytes = encode(m);
    if (shared && !legacy) {
        pending_.push_back({now + random_ms(20, 120), std::move(out)});
    } else {
        outgoing_.push_back(std::move(out));
    }
}

// ── Browsing ─────────────────────────────────────────────────────────────────

void Engine::browse(const std::string& type, Clock::time_point now) {
    browse_type_ = type;
    browse_name_ = service_type_name(type);
    next_browse_ = now + random_ms(20, 120);
    browse_interval_ = milliseconds(1000);
    asked_.clear();
}

void Engine::stop_browsing() {
    browse_type_.clear();
    browse_name_.clear();
    cache_.clear();
    asked_.clear();
}

void Engine::cache(const Message& response, Clock::time_point now) {
    for (const auto* section : {&response.answers, &response.additionals}) {
        for (const Record& r : *section) {
            if (r.type != type::PTR && r.type != type::SRV && r.type != type::TXT && r.type != type::A &&
                r.type != type::AAAA) {
                continue;
            }
            if (r.type == type::PTR && !same_name(r.name, browse_name_)) {
                continue;
            }
            if (r.cache_flush) {
                // This set replaces what we hold for the name and type, but
                // for records just received (RFC 6762 10.2).
                for (Cached& c : cache_) {
                    if (c.record.type == r.type && same_name(c.record.name, r.name) && !same_data(c.record, r) &&
                        now - c.received > milliseconds(1000)) {
                        c.expires = std::min(c.expires, now + milliseconds(1000));
                    }
                }
            }
            const auto existing = std::find_if(cache_.begin(), cache_.end(), [&](const Cached& c) {
                return same_name(c.record.name, r.name) && same_data(c.record, r);
            });
            if (r.ttl == 0) {
                // Goodbye: gone in a second (RFC 6762 10.1).
                if (existing != cache_.end()) {
                    existing->expires = std::min(existing->expires, now + milliseconds(1000));
                }
                continue;
            }
            Cached entry{r, now, now + seconds(r.ttl), r.ttl, 0};
            if (existing != cache_.end()) {
                *existing = std::move(entry);
            } else {
                cache_.push_back(std::move(entry));
            }
        }
    }
    if (cache_.size() > CACHE_LIMIT) {
        std::sort(cache_.begin(), cache_.end(), [](const Cached& a, const Cached& b) {
            return a.received > b.received;
        });
        cache_.resize(CACHE_LIMIT);
    }
}

void Engine::ask(const Name& name, std::uint16_t type, Clock::time_point now, std::vector<Question>& questions) {
    const std::string key = name_key(name) + std::to_string(type);
    const auto asked = asked_.find(key);
    if (asked != asked_.end() && now < asked->second.first) {
        return;
    }
    const milliseconds interval =
        asked == asked_.end() ? milliseconds(1000) : std::min(asked->second.second * 2, milliseconds(60000));
    asked_[key] = {now + interval, interval};
    questions.push_back({name, type, false});
}

void Engine::step_browsing(Clock::time_point now) {
    if (browse_type_.empty()) {
        return;
    }
    cache_.erase(std::remove_if(cache_.begin(), cache_.end(),
                                [&](const Cached& c) {
                                    return c.expires <= now;
                                }),
                 cache_.end());

    std::vector<Question> questions;
    std::vector<Record> known;
    if (now >= next_browse_) {
        questions.push_back({browse_name_, type::PTR, false});
        for (const Cached& c : cache_) {
            const auto left = std::chrono::duration_cast<seconds>(c.expires - now).count();
            if (c.record.type == type::PTR && same_name(c.record.name, browse_name_) &&
                left > static_cast<long long>(c.ttl / 2) && known.size() < 20) {
                Record r = c.record;
                r.ttl = static_cast<std::uint32_t>(left);
                known.push_back(std::move(r));
            }
        }
        next_browse_ = now + browse_interval_;
        browse_interval_ = std::min(browse_interval_ * 2, milliseconds(3600 * 1000));
    }

    // What the services we know of still lack, and records about to expire.
    std::vector<Name> instances;
    std::vector<Name> hosts;
    const auto has = [&](const Name& name, std::uint16_t t) {
        return std::any_of(cache_.begin(), cache_.end(), [&](const Cached& c) {
            return c.record.type == t && same_name(c.record.name, name);
        });
    };
    for (const Cached& c : cache_) {
        if (c.record.type == type::PTR && same_name(c.record.name, browse_name_)) {
            instances.push_back(c.record.target);
            if (!has(c.record.target, type::SRV)) {
                ask(c.record.target, type::SRV, now, questions);
            }
            if (!has(c.record.target, type::TXT)) {
                ask(c.record.target, type::TXT, now, questions);
            }
        }
    }
    for (const Cached& c : cache_) {
        if (c.record.type == type::SRV && std::any_of(instances.begin(), instances.end(), [&](const Name& n) {
                return same_name(n, c.record.name);
            })) {
            hosts.push_back(c.record.target);
            if (!has(c.record.target, type::A) && !has(c.record.target, type::AAAA)) {
                ask(c.record.target, type::A, now, questions);
                ask(c.record.target, type::AAAA, now, questions);
            }
        }
    }
    const auto among = [](const std::vector<Name>& names, const Name& name) {
        return std::any_of(names.begin(), names.end(), [&](const Name& n) {
            return same_name(n, name);
        });
    };
    for (Cached& c : cache_) {
        const std::uint16_t t = c.record.type;
        const bool wanted = (t == type::PTR) ||
                            ((t == type::SRV || t == type::TXT) && among(instances, c.record.name)) ||
                            ((t == type::A || t == type::AAAA) && among(hosts, c.record.name));
        if (!wanted || c.refreshes >= 2) {
            continue;
        }
        const double life = std::chrono::duration<double>(now - c.received).count() / static_cast<double>(c.ttl);
        if ((c.refreshes == 0 && life >= 0.8) || (c.refreshes == 1 && life >= 0.9)) {
            ++c.refreshes;
            questions.push_back({c.record.name, t, false});
        }
    }
    if (questions.empty()) {
        return;
    }
    std::set<std::string> seen;
    Message query;
    for (Question& q : questions) {
        if (seen.insert(name_key(q.name) + std::to_string(q.type)).second) {
            query.questions.push_back(std::move(q));
        }
    }
    query.answers = std::move(known);
    for (const Interface& i : interfaces_) {
        if (!i.v4.empty()) {
            send_on(i, Family::v4, query);
        }
        if (!i.v6.empty()) {
            send_on(i, Family::v6, query);
        }
    }
}

std::vector<ServiceInfo> Engine::services(Clock::time_point now) const {
    std::vector<ServiceInfo> out;
    if (browse_type_.empty()) {
        return out;
    }
    const auto latest = [&](const Name& name, std::uint16_t t) -> const Record* {
        const Cached* best = nullptr;
        for (const Cached& c : cache_) {
            if (c.expires > now && c.record.type == t && same_name(c.record.name, name) &&
                (best == nullptr || c.received > best->received)) {
                best = &c;
            }
        }
        return best == nullptr ? nullptr : &best->record;
    };
    std::set<std::string> done;
    for (const Cached& c : cache_) {
        if (c.expires <= now || c.record.type != type::PTR || !same_name(c.record.name, browse_name_) ||
            c.record.target.empty() || !done.insert(name_key(c.record.target)).second) {
            continue;
        }
        const Record* srv = latest(c.record.target, type::SRV);
        const Record* txt = latest(c.record.target, type::TXT);
        if (srv == nullptr || txt == nullptr) {
            continue;
        }
        std::vector<std::string> v4;
        std::vector<std::string> v6;
        for (const Cached& a : cache_) {
            if (a.expires <= now || !same_name(a.record.name, srv->target)) {
                continue;
            }
            if (a.record.type == type::A) {
                v4.push_back(v4_text(a.record.address.data()));
            } else if (a.record.type == type::AAAA && !link_local_v6(a.record.address)) {
                v6.push_back(v6_text(a.record.address));
            }
        }
        ServiceInfo info;
        for (auto* list : {&v4, &v6}) {
            std::sort(list->begin(), list->end());
            list->erase(std::unique(list->begin(), list->end()), list->end());
            for (const std::string& ip : *list) {
                transport::Address address(ip, srv->port);
                if (address.is_valid()) {
                    info.addresses.push_back(address);
                }
            }
        }
        if (info.addresses.empty()) {
            continue;
        }
        info.name = c.record.target[0];
        info.type = browse_type_;
        info.host = to_string(srv->target) + ".";
        info.port = srv->port;
        info.txt = decode_txt(txt->txt.data(), txt->txt.size());
        out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const ServiceInfo& a, const ServiceInfo& b) {
        return a.name < b.name;
    });
    return out;
}

// ── Driving ──────────────────────────────────────────────────────────────────

void Engine::receive(const std::uint8_t* data, std::size_t size, const transport::Address& from,
                     std::uint32_t interface, Family family, Clock::time_point now) {
    const auto message = decode(data, size);
    if (!message) {
        return;
    }
    if (message->response) {
        if (phase_ != Phase::idle && conflicts(*message)) {
            // Which name lost: the instance's if a different SRV claims it,
            // else the host's.
            const Record srv = srv_record();
            bool instance = false;
            for (const auto* section : {&message->answers, &message->additionals}) {
                for (const Record& r : *section) {
                    instance = instance || (r.type == type::SRV && r.ttl > 0 && same_name(r.name, instance_name()) &&
                                            !same_data(r, srv));
                }
            }
            if (instance) {
                ++instance_renames_;
                const std::string suffix = " (" + std::to_string(instance_renames_ + 1) + ")";
                instance_ = instance_base_.substr(0, 63 - suffix.size()) + suffix;
            } else {
                ++host_renames_;
                const std::string suffix = "-" + std::to_string(host_renames_ + 1);
                host_ = host_base_.substr(0, 63 - suffix.size()) + suffix;
            }
            rename(now);
        }
        if (!browse_type_.empty()) {
            cache(*message, now);
        }
        return;
    }
    if (phase_ == Phase::probing && !message->authorities.empty() && loses_tiebreak(*message)) {
        start_probing(now, milliseconds(1000));
        return;
    }
    if (phase_ == Phase::announcing || phase_ == Phase::registered) {
        answer(*message, from, interface, family, now);
    }
}

void Engine::tick(Clock::time_point now) {
    step_advertising(now);
    step_browsing(now);
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (it->when <= now) {
            outgoing_.push_back(std::move(it->packet));
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace systems::leal::campello_net::discovery::mdns
