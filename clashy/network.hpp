#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace clashy {
std::vector<std::wstring> network_list(std::wstring_view text);

// An empty bind address means the default listener. A LAN-only bind has no local endpoint.
std::optional<std::wstring> local_proxy_host(std::wstring bind);

struct ProxyPorts {
    int http, socks;
    constexpr ProxyPorts(int mixed, int http_port, int socks_port)
        : http(http_port ? http_port : mixed), socks(socks_port ? socks_port : mixed) {}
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
}
