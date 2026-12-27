#include "network.hpp"
#include <algorithm>
#include <charconv>
#include <format>
#include <stdexcept>

#ifdef __APPLE__
#include <Network/Network.h>
#include <cstring>
#include <memory>
#include <type_traits>
#endif

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

namespace clashy {
// Encode a single UTF-8 segment or query value. Escape dots so names like
// ".." stay within their segment, and '+' so Go won't read it as a space.
std::string url_component(std::string_view value) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(value.size());
    for (unsigned char c : value) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '~') {
            result += static_cast<char>(c);
        } else {
            result += '%';
            result += hex[c >> 4];
            result += hex[c & 15];
        }
    }
    return result;
}

std::string LatencyTest::path() const {
    auto path = provider.empty() ? "proxies/" + url_component(name) + "/delay" :
        "providers/proxies/" + url_component(provider) + "/" + url_component(name) + "/healthcheck";
    path += "?timeout=5000&url=" + url_component(url);
    if (!expected.empty()) path += "&expected=" + url_component(expected);
    return path;
}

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

std::optional<std::wstring> local_proxy_host(std::wstring bind) {
    if (bind.empty() || bind == L"*" || bind == L"0.0.0.0" || bind == L"::" || bind == L"[::]")
        return L"127.0.0.1";
    if (bind == L"::1" || bind == L"[::1]") return L"::1";
    if (bind.starts_with(L"127.")) return bind;
    return std::nullopt;
}

namespace {
bool parse_address(int family, std::string_view address, std::array<unsigned char, 16>& bytes) {
    char buffer[INET6_ADDRSTRLEN];
    if (address.empty() || address.size() >= sizeof(buffer) || address.contains('\0') || address.contains('%'))
        return false;
    address.copy(buffer, address.size());
    buffer[address.size()] = '\0';
#ifdef __APPLE__
    // Network.framework accepts abbreviated IPv4 addresses, but converts
    // IPv4-mapped IPv6 endpoints to IPv4. Keep IPv6 prefixes at 128 bits.
    if (family == AF_INET) {
        if (address.contains(':')) return false;
        std::unique_ptr<std::remove_pointer_t<nw_endpoint_t>, decltype(&nw_release)>
            endpoint(nw_endpoint_create_host(buffer, "0"), nw_release);
        auto addr = endpoint ? nw_endpoint_get_address(endpoint.get()) : nullptr;
        if (!addr || addr->sa_family != AF_INET) return false;
        auto ip = reinterpret_cast<sockaddr_in const*>(addr);
        std::memcpy(bytes.data(), &ip->sin_addr, sizeof(ip->sin_addr));
        return true;
    }
#endif
    return inet_pton(family, buffer, bytes.data()) == 1;
}
}

Prefix::Prefix(std::string_view text) {
    auto slash = text.find('/');
    auto address = text.substr(0, slash);
    family = address.find(':') == address.npos ? AF_INET : AF_INET6;
    if (slash != text.npos && parse_address(family, address, bytes)) {
        auto begin = text.data() + slash + 1;
        auto end = text.data() + text.size();
        auto parsed = std::from_chars(begin, end, bits);
        if (parsed.ec == std::errc{} && parsed.ptr == end && *begin != '-' &&
            bits >= 0 && bits <= (family == AF_INET ? 32 : 128)) return;
    }
    throw std::runtime_error(std::format("Invalid IPv4 or IPv6 CIDR range “{}”.", text));
}

bool Prefix::contains(std::string_view host) const {
    std::array<unsigned char, 16> other{};
    if (!parse_address(family, host, other)) return false;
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
