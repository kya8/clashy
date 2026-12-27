#pragma once
#include <clashy/desktop/model.hpp>
#include <filesystem>
#include <winrt/Windows.Data.Json.h>

namespace clashy {
namespace fs = std::filesystem;
using namespace winrt::Windows::Data::Json;

fs::path data_path();
fs::path bundled_core();
bool login_enabled();
void set_login(bool enabled);
std::string read_file(fs::path const& path);
void write_file(fs::path const& path, std::string_view data);
Settings read_settings(fs::path const& path);
void write_settings(fs::path const& path, Settings const& settings);
wstring string_field(JsonObject const& obj, wstring_view name);
std::string json(JsonObject const& obj);
void put(JsonObject const& obj, wstring_view key, wstring_view value);
}
