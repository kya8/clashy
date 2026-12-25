#pragma once
#include "model.hpp"

namespace clashy {
void validate_yaml(std::string const& yaml);
std::string configuration(std::string const& yaml, Settings const& settings,
                          uint16_t port = 0, std::string_view secret = {});
}
