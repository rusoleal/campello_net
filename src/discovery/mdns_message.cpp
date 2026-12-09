#include "campello_net/discovery/mdns_message.hpp"

#include <algorithm>
#include <map>

namespace systems::leal::campello_net::discovery::mdns {

namespace {

char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lower(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        c = lower(c);
    }
    return out;
}

// ── Writing ──────────────────────────────────────────────────────────────────

class Writer {
public:
    std::vector<std::uint8_t> bytes;

    void u8(std::uint8_t v) {
        bytes.push_back(v);
    }

    void u16(std::uint16_t v) {
        bytes.push_back(static_cast<std::uint8_t>(v >> 8));
        bytes.push_back(static_cast<std::uint8_t>(v & 0xff));
    }

    void u32(std::uint32_t v) {
        u16(static_cast<std::uint16_t>(v >> 16));
        u16(static_cast<std::uint16_t>(v & 0xffff));
    }

    void put(const std::uint8_t* data, std::size_t size) {
        bytes.insert(bytes.end(), data, data + size);
    }

    /// Writes `name`, pointing at an earlier copy of its longest suffix.
    void name(const Name& labels) {
        Name fitted;
        std::size_t total = 1;
        for (const std::string& label : labels) {
            const std::string cut = label.substr(0, 63);
            if (cut.empty() || total + 1 + cut.size() > 255) {
                break;
            }
            total += 1 + cut.size();
            fitted.push_back(cut);
        }
        for (std::size_t i = 0; i < fitted.size(); ++i) {
            const std::string key = suffix_key(fitted, i);
            const auto earlier = suffixes_.find(key);
            if (earlier != suffixes_.end()) {
                u16(static_cast<std::uint16_t>(0xc000 | earlier->second));
                return;
            }
            if (bytes.size() < 0x4000) {
                suffixes_.emplace(key, static_cast<std::uint16_t>(bytes.size()));
            }
            u8(static_cast<std::uint8_t>(fitted[i].size()));
            put(reinterpret_cast<const std::uint8_t*>(fitted[i].data()), fitted[i].size());
        }
        u8(0);
    }

private:
    std::map<std::string, std::uint16_t> suffixes_; // lower-cased suffix -> offset

    static std::string suffix_key(const Name& labels, std::size_t from) {
        std::string key;
        for (std::size_t i = from; i < labels.size(); ++i) {
            key += static_cast<char>(labels[i].size());
            key += lower(labels[i]);
        }
        return key;
    }
};

void write_record(Writer& w, const Record& r) {
    w.name(r.name);
    w.u16(r.type);
    w.u16(static_cast<std::uint16_t>(CLASS_IN | (r.cache_flush ? 0x8000 : 0)));
    w.u32(r.ttl);
    const std::size_t length_at = w.bytes.size();
    w.u16(0);
    const std::size_t start = w.bytes.size();
    switch (r.type) {
    case type::A:
        w.put(r.address.data(), 4);
        break;
    case type::AAAA:
        w.put(r.address.data(), 16);
        break;
    case type::PTR:
        w.name(r.target);
        break;
    case type::SRV:
        w.u16(r.priority);
        w.u16(r.weight);
        w.u16(r.port);
        w.name(r.target);
        break;
    case type::TXT:
        if (r.txt.empty()) {
            w.u8(0);
        } else {
            w.put(r.txt.data(), r.txt.size());
        }
        break;
    case type::NSEC: {
        // Next name uncompressed (RFC 6762 18.14 allows compression, but RFC
        // 4034 doesn't; uncompressed reads everywhere), then the bitmap.
        Writer plain;
        plain.name(r.target);
        w.put(plain.bytes.data(), plain.bytes.size());
        std::map<std::uint8_t, std::array<std::uint8_t, 32>> windows;
        for (const std::uint16_t t : r.types) {
            auto& bits = windows[static_cast<std::uint8_t>(t >> 8)];
            const std::uint8_t low = static_cast<std::uint8_t>(t & 0xff);
            bits[low / 8] = static_cast<std::uint8_t>(bits[low / 8] | (0x80 >> (low % 8)));
        }
        for (const auto& [window, bits] : windows) {
            std::size_t used = 32;
            while (used > 0 && bits[used - 1] == 0) {
                --used;
            }
            w.u8(window);
            w.u8(static_cast<std::uint8_t>(used));
            w.put(bits.data(), used);
        }
        break;
    }
    default:
        w.put(r.data.data(), r.data.size());
        break;
    }
    const std::size_t length = w.bytes.size() - start;
    w.bytes[length_at] = static_cast<std::uint8_t>(length >> 8);
    w.bytes[length_at + 1] = static_cast<std::uint8_t>(length & 0xff);
}

// ── Reading ──────────────────────────────────────────────────────────────────

class Reader {
public:
    Reader(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

    bool ok = true;
    std::size_t at = 0;

    std::uint8_t u8() {
        if (!need(1)) {
            return 0;
        }
        return data_[at++];
    }

    std::uint16_t u16() {
        if (!need(2)) {
            return 0;
        }
        const auto v = static_cast<std::uint16_t>((data_[at] << 8) | data_[at + 1]);
        at += 2;
        return v;
    }

    std::uint32_t u32() {
        const std::uint32_t high = u16();
        return (high << 16) | u16();
    }

    bool take(std::uint8_t* out, std::size_t size) {
        if (!need(size)) {
            return false;
        }
        std::copy(data_ + at, data_ + at + size, out);
        at += size;
        return true;
    }

    /// A name at `at`, following pointers to earlier offsets only.
    Name name() {
        Name labels;
        std::size_t total = 1;
        std::size_t cursor = at;
        bool jumped = false;
        for (;;) {
            if (cursor >= size_) {
                ok = false;
                return {};
            }
            const std::uint8_t length = data_[cursor];
            if ((length & 0xc0) == 0xc0) {
                if (cursor + 1 >= size_) {
                    ok = false;
                    return {};
                }
                const std::size_t target = static_cast<std::size_t>(((length & 0x3f) << 8) | data_[cursor + 1]);
                if (target >= cursor) {
                    ok = false; // forward or to itself: a loop.
                    return {};
                }
                if (!jumped) {
                    at = cursor + 2;
                    jumped = true;
                }
                cursor = target;
                continue;
            }
            if ((length & 0xc0) != 0) {
                ok = false; // the reserved label types.
                return {};
            }
            if (length == 0) {
                if (!jumped) {
                    at = cursor + 1;
                }
                return labels;
            }
            total += 1u + length;
            if (total > 255 || cursor + 1 + length > size_) {
                ok = false;
                return {};
            }
            labels.emplace_back(reinterpret_cast<const char*>(data_ + cursor + 1), length);
            cursor += 1u + length;
        }
    }

    [[nodiscard]] std::size_t size() const noexcept {
        return size_;
    }

private:
    const std::uint8_t* data_;
    std::size_t size_;

    bool need(std::size_t n) {
        if (!ok || n > size_ - at) {
            ok = false;
            return false;
        }
        return true;
    }
};

bool read_record(Reader& r, Record& out) {
    out.name = r.name();
    out.type = r.u16();
    const std::uint16_t klass = r.u16();
    out.cache_flush = (klass & 0x8000) != 0;
    out.ttl = r.u32();
    const std::uint16_t length = r.u16();
    if (!r.ok || length > r.size() - r.at) {
        return false;
    }
    const std::size_t end = r.at + length;
    switch (out.type) {
    case type::A:
        if (length != 4) {
            return false;
        }
        r.take(out.address.data(), 4);
        break;
    case type::AAAA:
        if (length != 16) {
            return false;
        }
        r.take(out.address.data(), 16);
        break;
    case type::PTR:
        out.target = r.name();
        break;
    case type::SRV:
        out.priority = r.u16();
        out.weight = r.u16();
        out.port = r.u16();
        out.target = r.name();
        break;
    case type::TXT:
        out.txt.resize(length);
        r.take(out.txt.data(), length);
        break;
    case type::NSEC: {
        out.target = r.name();
        while (r.ok && r.at < end) {
            const std::uint8_t window = r.u8();
            const std::uint8_t used = r.u8();
            if (used == 0 || used > 32) {
                return false;
            }
            for (std::uint8_t i = 0; i < used && r.ok; ++i) {
                const std::uint8_t bits = r.u8();
                for (int bit = 0; bit < 8; ++bit) {
                    if ((bits & (0x80 >> bit)) != 0) {
                        out.types.push_back(static_cast<std::uint16_t>((window << 8) | (i * 8 + bit)));
                    }
                }
            }
        }
        break;
    }
    default:
        out.data.resize(length);
        r.take(out.data.data(), length);
        break;
    }
    return r.ok && r.at == end;
}

} // namespace

bool same_name(const Name& a, const Name& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].size() != b[i].size() || lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

Name service_type_name(const std::string& type) {
    Name name;
    std::size_t from = 0;
    while (from <= type.size()) {
        const std::size_t dot = type.find('.', from);
        const std::size_t end = dot == std::string::npos ? type.size() : dot;
        if (end > from) {
            name.push_back(type.substr(from, end - from));
        }
        if (dot == std::string::npos) {
            break;
        }
        from = dot + 1;
    }
    name.push_back("local");
    return name;
}

std::string to_string(const Name& name) {
    std::string out;
    for (const std::string& label : name) {
        if (!out.empty()) {
            out += '.';
        }
        for (const char c : label) {
            if (c == '.' || c == '\\') {
                out += '\\';
            }
            out += c;
        }
    }
    return out;
}

std::vector<std::uint8_t> encode(const Message& message) {
    Writer w;
    w.u16(message.id);
    std::uint16_t flags = 0;
    if (message.response) {
        flags |= 0x8000;
    }
    if (message.authoritative) {
        flags |= 0x0400;
    }
    if (message.truncated) {
        flags |= 0x0200;
    }
    w.u16(flags);
    w.u16(static_cast<std::uint16_t>(message.questions.size()));
    w.u16(static_cast<std::uint16_t>(message.answers.size()));
    w.u16(static_cast<std::uint16_t>(message.authorities.size()));
    w.u16(static_cast<std::uint16_t>(message.additionals.size()));
    for (const Question& q : message.questions) {
        w.name(q.name);
        w.u16(q.type);
        w.u16(static_cast<std::uint16_t>(CLASS_IN | (q.unicast_response ? 0x8000 : 0)));
    }
    for (const auto* section : {&message.answers, &message.authorities, &message.additionals}) {
        for (const Record& r : *section) {
            write_record(w, r);
        }
    }
    return w.bytes;
}

std::optional<Message> decode(const std::uint8_t* data, std::size_t size) {
    if (data == nullptr) {
        return std::nullopt;
    }
    Reader r(data, size);
    Message m;
    m.id = r.u16();
    const std::uint16_t flags = r.u16();
    m.response = (flags & 0x8000) != 0;
    m.authoritative = (flags & 0x0400) != 0;
    m.truncated = (flags & 0x0200) != 0;
    const std::uint16_t questions = r.u16();
    const std::uint16_t answers = r.u16();
    const std::uint16_t authorities = r.u16();
    const std::uint16_t additionals = r.u16();
    if (!r.ok) {
        return std::nullopt;
    }
    for (std::uint16_t i = 0; i < questions; ++i) {
        Question q;
        q.name = r.name();
        q.type = r.u16();
        q.unicast_response = (r.u16() & 0x8000) != 0;
        if (!r.ok) {
            return std::nullopt;
        }
        m.questions.push_back(std::move(q));
    }
    const std::pair<std::uint16_t, std::vector<Record>*> sections[] = {
        {answers, &m.answers}, {authorities, &m.authorities}, {additionals, &m.additionals}};
    for (const auto& [count, records] : sections) {
        for (std::uint16_t i = 0; i < count; ++i) {
            Record record;
            if (!read_record(r, record)) {
                return std::nullopt;
            }
            records->push_back(std::move(record));
        }
    }
    return m;
}

} // namespace systems::leal::campello_net::discovery::mdns
