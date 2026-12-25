#pragma once

#include <array>
#include <string>
#include <vector>

namespace clashy {
std::vector<std::wstring> network_list(std::wstring_view text);

class Prefix {
    std::array<unsigned char, 16> bytes{};
    int family{}, bits{};
public:
    explicit Prefix(std::string const& text);
    bool contains(std::string const& host) const;
    std::vector<std::wstring> ipv4_patterns() const;
};
}
