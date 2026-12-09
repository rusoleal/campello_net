#include "campello_net/discovery/service_discovery.hpp"

namespace systems::leal::campello_net::discovery {

namespace {

bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

} // namespace

bool is_valid_service_type(const std::string& type) {
    const std::string tcp = "._tcp";
    const std::string udp = "._udp";
    if (type.size() < 2 + tcp.size() || type[0] != '_') {
        return false;
    }
    const std::string end = type.substr(type.size() - tcp.size());
    if (end != tcp && end != udp) {
        return false;
    }
    const std::string name = type.substr(1, type.size() - 1 - tcp.size());
    if (name.empty() || name.size() > 15 || name.front() == '-' || name.back() == '-') {
        return false;
    }
    bool letter = false;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (c == '-') {
            if (i > 0 && name[i - 1] == '-') {
                return false;
            }
            continue;
        }
        if (is_letter(c)) {
            letter = true;
        } else if (!is_digit(c)) {
            return false;
        }
    }
    return letter;
}

bool encode_txt(const TxtRecord& txt, std::vector<std::uint8_t>& out, std::string& error) {
    out.clear();
    for (const auto& [key, value] : txt) {
        if (key.empty()) {
            error = "a TXT key is empty";
            return false;
        }
        for (const char c : key) {
            if (c < 0x20 || c > 0x7e || c == '=') {
                error = "TXT key \"" + key + "\" has '=' or a byte outside printable ASCII";
                return false;
            }
        }
        const std::size_t size = key.size() + (value.empty() ? 0 : 1 + value.size());
        if (size > 255) {
            error = "TXT entry \"" + key + "\" is over 255 bytes";
            return false;
        }
        out.push_back(static_cast<std::uint8_t>(size));
        out.insert(out.end(), key.begin(), key.end());
        if (!value.empty()) {
            out.push_back('=');
            out.insert(out.end(), value.begin(), value.end());
        }
    }
    if (out.empty()) {
        out.push_back(0);
    }
    return true;
}

TxtRecord decode_txt(const std::uint8_t* data, std::size_t size) {
    TxtRecord txt;
    std::size_t at = 0;
    while (data != nullptr && at < size) {
        const std::size_t length = data[at++];
        if (length > size - at) {
            break;
        }
        const std::string entry(reinterpret_cast<const char*>(data + at), length);
        at += length;
        const std::size_t equals = entry.find('=');
        std::string key = entry.substr(0, equals);
        if (key.empty()) {
            continue;
        }
        for (char& c : key) {
            c = lower(c);
        }
        std::string value = equals == std::string::npos ? std::string() : entry.substr(equals + 1);
        txt.emplace(std::move(key), std::move(value));
    }
    return txt;
}

} // namespace systems::leal::campello_net::discovery
