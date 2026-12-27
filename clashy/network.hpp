#pragma once

#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace clashy {
inline constexpr std::wstring_view default_test_url = L"https://www.gstatic.com/generate_204";

std::string url_component(std::string_view value);

struct LatencyTest {
    std::string name, provider, url, expected;
    std::string path() const;
};

// Compare Mihomo's ASCII type names directly in UTF-8 and wide strings.
constexpr bool is_selector(auto const& type) {
    return std::ranges::equal(std::basic_string_view(type), std::string_view("Selector"));
}

constexpr bool is_endpoint(auto const& type, bool has_members) {
    using namespace std::literals::string_view_literals;
    constexpr std::array builtins{"Direct"sv, "Reject"sv, "RejectDrop"sv, "Compatible"sv,
                                  "Pass"sv, "PassRule"sv, "Rematch"sv, "Dns"sv};
    return !has_members && std::ranges::none_of(builtins, [&](auto name) {
        return std::ranges::equal(std::basic_string_view(type), name);
    });
}

std::vector<std::wstring> network_list(std::wstring_view text);

// An empty bind address means the default listener. A LAN-only bind has no local endpoint.
std::optional<std::wstring> local_proxy_host(std::wstring bind);

// Mihomo filters the client's source address, even when the listener
// binds a different address in 127.0.0.0/8.
constexpr std::string_view local_proxy_client(std::string_view host) {
    return host == "::1" ? "::1" : "127.0.0.1";
}

struct ProxyPorts {
    int http, socks;
    constexpr ProxyPorts(int mixed, int http_port, int socks_port)
        : http(http_port ? http_port : mixed), socks(socks_port ? socks_port : mixed) {}
    constexpr bool enabled() const { return http || socks; }
};

class Prefix {
    std::array<unsigned char, 16> bytes{};
    int family{}, bits{};
public:
    explicit Prefix(std::string_view text);
    bool contains(std::string_view host) const;
    std::vector<std::wstring> ipv4_patterns() const;
};

// A missing allowlist permits all hosts. An explicitly empty one permits none.
template<class Ranges, class Text>
bool lan_allows(std::string_view host, Ranges const& allowed, Ranges const& denied, Text text) {
    auto includes = [&](auto const& ranges) {
        for (auto const& entry : ranges)
            if (Prefix(text(entry)).contains(host)) return true;
        return false;
    };
    return (!allowed || includes(*allowed)) && (!denied || !includes(*denied));
}

using Prefixes = std::optional<std::vector<Prefix>>;
inline bool lan_allows(std::string_view host, Prefixes const& allowed, Prefixes const& denied) {
    return lan_allows(host, allowed, denied, std::identity{});
}
}
