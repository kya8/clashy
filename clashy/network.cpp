#include "network.hpp"
#include <algorithm>
#include <charconv>
#include <stdexcept>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

namespace clashy {
std::vector<std::wstring> network_list(std::wstring_view text) {
    std::vector<std::wstring> result;
    while (!text.empty()) {
        auto end = text.find_first_of(L";,\r\n");
        auto item = text.substr(0, end);
        auto start = item.find_first_not_of(L" \t");
        if (start != item.npos)
            result.emplace_back(item.substr(start, item.find_last_not_of(L" \t") - start + 1));
        if (end == text.npos) break;
        text.remove_prefix(end + 1);
    }
    return result;
}

Prefix::Prefix(std::string const& text) {
    auto slash = text.find('/');
    auto address = text.substr(0, slash);
    family = address.find(':') == address.npos ? AF_INET : AF_INET6;
    if (slash != text.npos && address.find('\0') == address.npos && inet_pton(family, address.c_str(), bytes.data()) == 1) {
        auto begin = text.data() + slash + 1;
        auto end = text.data() + text.size();
        auto parsed = std::from_chars(begin, end, bits);
        if (parsed.ec == std::errc{} && parsed.ptr == end && *begin != '-' &&
            bits >= 0 && bits <= (family == AF_INET ? 32 : 128)) return;
    }
    throw std::runtime_error("Invalid IPv4 or IPv6 CIDR range “" + text + "”.");
}

bool Prefix::contains(std::string const& host) const {
    std::array<unsigned char, 16> other{};
    if (inet_pton(family, host.c_str(), other.data()) != 1) return false;
    int n = bits / 8, rest = bits % 8;
    if (!std::equal(bytes.begin(), bytes.begin() + n, other.begin())) return false;
    return !rest || ((bytes[n] ^ other[n]) >> (8 - rest)) == 0;
}

// Expand only the partially masked octet for proxy APIs that accept wildcards.
std::vector<std::wstring> Prefix::ipv4_patterns() const {
    if (family != AF_INET) throw std::runtime_error("Proxy bypass ranges must be IPv4.");
    std::vector<std::wstring> patterns;
    if (!bits) return {L"*.*.*.*"};
    int last = (bits - 1) / 8;
    int count = 1 << (8 * (last + 1) - bits);
    int base = bytes[last] & ~(count - 1);
    std::wstring prefix;
    for (int i = 0; i < last; ++i) prefix += std::to_wstring(bytes[i]) + L".";
    for (int i = 0; i < count; ++i)
        patterns.push_back(prefix + std::to_wstring(base + i) + (last < 3 ? L".*" : L""));
    return patterns;
}
}
