#include "campello_net/discovery/mdns_message.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace systems::leal::campello_net::discovery::mdns;

namespace {

Message sample() {
    Message m;
    m.response = true;
    m.authoritative = true;

    Record ptr;
    ptr.name = service_type_name("_campello-fui._tcp");
    ptr.type = type::PTR;
    ptr.ttl = 4500;
    ptr.target = {"Stage left TV. 2", "_campello-fui", "_tcp", "local"};
    m.answers.push_back(ptr);

    Record srv;
    srv.name = ptr.target;
    srv.type = type::SRV;
    srv.cache_flush = true;
    srv.ttl = 120;
    srv.port = 7400;
    srv.target = {"viewer-1", "local"};
    m.additionals.push_back(srv);

    Record txt;
    txt.name = ptr.target;
    txt.type = type::TXT;
    txt.cache_flush = true;
    txt.ttl = 4500;
    txt.txt = {5, 'i', 'd', '=', '4', '2'};
    m.additionals.push_back(txt);

    Record a;
    a.name = srv.target;
    a.type = type::A;
    a.cache_flush = true;
    a.ttl = 120;
    a.address = {192, 168, 0, 7};
    m.additionals.push_back(a);

    Record aaaa = a;
    aaaa.type = type::AAAA;
    aaaa.address = {0xfd, 0xea, 0x04, 0x85, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    m.additionals.push_back(aaaa);

    Record nsec;
    nsec.name = srv.target;
    nsec.type = type::NSEC;
    nsec.cache_flush = true;
    nsec.ttl = 120;
    nsec.target = srv.target;
    nsec.types = {type::A, type::AAAA};
    m.additionals.push_back(nsec);

    Record other;
    other.name = srv.target;
    other.type = 13; // HINFO
    other.ttl = 120;
    other.data = {3, 'a', 'r', 'm', 5, 'l', 'i', 'n', 'u', 'x'};
    m.additionals.push_back(other);
    return m;
}

} // namespace

TEST_CASE("mDNS names") {
    CHECK(service_type_name("_googlecast._tcp") == Name{"_googlecast", "_tcp", "local"});
    CHECK(same_name({"Stage", "LOCAL"}, {"stage", "local"}));
    CHECK_FALSE(same_name({"Stage", "local"}, {"Stage2", "local"}));
    CHECK_FALSE(same_name({"a", "b"}, {"a"}));
    CHECK(to_string({"Stage left TV. 2", "_tcp", "local"}) == "Stage left TV\\. 2._tcp.local");
}

TEST_CASE("mDNS messages round-trip, every record type") {
    Message query;
    query.questions.push_back({service_type_name("_campello-fui._tcp"), type::PTR, true});
    query.questions.push_back({{"viewer-1", "local"}, type::ANY, false});
    query.answers = sample().answers; // known answers
    query.truncated = true;
    const auto q = encode(query);
    const auto q_back = decode(q.data(), q.size());
    REQUIRE(q_back);
    CHECK(*q_back == query);

    const Message response = sample();
    const auto bytes = encode(response);
    const auto back = decode(bytes.data(), bytes.size());
    REQUIRE(back);
    CHECK(*back == response);
}

TEST_CASE("mDNS names are compressed") {
    const Message m = sample();
    const auto bytes = encode(m);
    std::size_t uncompressed = 12;
    for (const auto* section : {&m.answers, &m.additionals}) {
        for (const Record& r : *section) {
            for (const auto& label : r.name) {
                uncompressed += 1 + label.size();
            }
            uncompressed += 1 + 10;
        }
    }
    CHECK(bytes.size() < uncompressed);
    // "_campello-fui" is written once.
    const std::string text(bytes.begin(), bytes.end());
    CHECK(text.find("_campello-fui") == text.rfind("_campello-fui"));
}

TEST_CASE("mDNS decodes a response written by hand") {
    // A response: PTR _http._tcp.local -> Web._http._tcp.local, the target
    // compressed to a pointer at offset 12 (the answer's own name).
    const std::vector<std::uint8_t> packet{
        0x00, 0x00, 0x84, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, // header
        0x05, '_',  'h',  't',  't',  'p',  0x04, '_',  't',  'c',  'p',  0x05, 'l',
        'o',  'c',  'a',  'l',  0x00, 0x00, 0x0c, 0x00, 0x01, 0x00, 0x00, 0x11, 0x94, // PTR, IN, TTL 4500
        0x00, 0x06, 0x03, 'W',  'e',  'b',  0xc0, 0x0c,                               // "Web" + pointer to 12
    };
    const auto m = decode(packet.data(), packet.size());
    REQUIRE(m);
    CHECK(m->response);
    CHECK(m->authoritative);
    REQUIRE(m->answers.size() == 1);
    CHECK(m->answers[0].name == Name{"_http", "_tcp", "local"});
    CHECK(m->answers[0].type == type::PTR);
    CHECK(m->answers[0].ttl == 4500);
    CHECK(m->answers[0].target == Name{"Web", "_http", "_tcp", "local"});
}

TEST_CASE("mDNS refuses malformed messages") {
    CHECK_FALSE(decode(nullptr, 0));
    const std::vector<std::uint8_t> short_header{0, 0, 0x84, 0};
    CHECK_FALSE(decode(short_header.data(), short_header.size()));

    // One question whose name points at itself.
    const std::vector<std::uint8_t> loop{0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0xc0, 12, 0, 12, 0, 1};
    CHECK_FALSE(decode(loop.data(), loop.size()));

    // A pointer forward.
    const std::vector<std::uint8_t> forward{0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0xc0, 16, 0, 12, 0, 1, 0};
    CHECK_FALSE(decode(forward.data(), forward.size()));

    // Every cut of a good message.
    const auto bytes = encode(sample());
    for (std::size_t size = 0; size < bytes.size(); ++size) {
        CHECK_FALSE(decode(bytes.data(), size));
    }

    // A record whose data runs past its length.
    Message m;
    Record a;
    a.name = {"x", "local"};
    a.type = type::A;
    m.answers.push_back(a);
    auto broken = encode(m);
    broken[broken.size() - 5] = 5; // rdlength 4 -> 5
    CHECK_FALSE(decode(broken.data(), broken.size()));
}

TEST_CASE("mDNS cuts labels and names that are too long") {
    Message m;
    m.questions.push_back({{std::string(70, 'x'), "local"}, type::A, false});
    const auto bytes = encode(m);
    const auto back = decode(bytes.data(), bytes.size());
    REQUIRE(back);
    CHECK(back->questions[0].name == Name{std::string(63, 'x'), "local"});

    Message long_name;
    long_name.questions.push_back({Name(10, std::string(40, 'y')), type::A, false});
    const auto long_bytes = encode(long_name);
    const auto long_back = decode(long_bytes.data(), long_bytes.size());
    REQUIRE(long_back);
    CHECK(long_back->questions[0].name.size() == 6); // 6 * 41 + 1 <= 255
}
