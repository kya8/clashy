#include "pch.h"
#include "Proxy.hpp"
#include <wininet.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <clashy/network.hpp>

namespace clashy {
namespace {
struct ProxyOptions {
    DWORD flags{};
    wstring server, bypass;

    void access(bool write) {
        INTERNET_PER_CONN_OPTIONW fields[3]{};
        fields[0].dwOption = write ? INTERNET_PER_CONN_FLAGS : INTERNET_PER_CONN_FLAGS_UI;
        fields[1].dwOption = INTERNET_PER_CONN_PROXY_SERVER;
        fields[2].dwOption = INTERNET_PER_CONN_PROXY_BYPASS;
        INTERNET_PER_CONN_OPTION_LISTW list{sizeof(list), nullptr, 3, 0, fields};
        DWORD size = sizeof(list);
        if (write) {
            fields[0].Value.dwValue = flags;
            fields[1].Value.pszValue = server.data();
            fields[2].Value.pszValue = bypass.data();
            winrt::check_bool(InternetSetOptionW(nullptr, INTERNET_OPTION_PER_CONNECTION_OPTION, &list, size));
            InternetSetOptionW(nullptr, INTERNET_OPTION_SETTINGS_CHANGED, nullptr, 0);
            InternetSetOptionW(nullptr, INTERNET_OPTION_REFRESH, nullptr, 0);
        } else {
            winrt::check_bool(InternetQueryOptionW(nullptr, INTERNET_OPTION_PER_CONNECTION_OPTION, &list, &size));
            std::unique_ptr<wchar_t, decltype(&GlobalFree)> host(fields[1].Value.pszValue, GlobalFree);
            std::unique_ptr<wchar_t, decltype(&GlobalFree)> skip(fields[2].Value.pszValue, GlobalFree);
            flags = fields[0].Value.dwValue;
            if (host) server = host.get();
            if (skip) bypass = skip.get();
        }
    }
};
}

wstring bypass_patterns(wstring const& text) {
    wstring result;
    auto append = [&](wstring const& item) {
        if (!result.empty()) result += L";";
        result += item;
    };
    auto items = network_list(text);
    if (items.size() > 256) throw std::runtime_error("The bypass list supports up to 256 entries.");
    for (auto const& item : items) {
        auto value = winrt::to_string(item);
        if (value.size() > 253) throw std::runtime_error("Each bypass entry must fit within 253 bytes.");
        if (item.find('/') != item.npos) {
            for (auto const& pattern : Prefix(value).ipv4_patterns()) append(pattern);
        } else if (item.find(':') != item.npos) {
            auto address = item.starts_with(L"[") && item.ends_with(L"]") ? item.substr(1, item.size() - 2) : item;
            in6_addr ip{};
            if (InetPtonW(AF_INET6, address.c_str(), &ip) != 1)
                throw std::runtime_error("Invalid IPv6 bypass address “" + value + "”.");
            append(L"[" + address + L"]");
        } else {
            if (item != L"<local>" && !std::ranges::all_of(item, [](wchar_t c) {
                    return IsCharAlphaNumericW(c) || wstring_view(L".-_*").find(c) != wstring_view::npos;
                }))
                throw std::runtime_error("Invalid proxy bypass pattern “" + value + "”.");
            append(item);
        }
    }
    return result;
}

void SystemProxy::enable(CoreStatus const& status, wstring const& bypass) {
    if (!status.proxy_error.empty()) throw std::runtime_error(winrt::to_string(status.proxy_error));
    if (!status.ports.enabled()) throw std::runtime_error("Enable a local proxy port first.");
    if (status.host != L"::1" && !Prefix("127.0.0.0/8").contains(winrt::to_string(status.host)))
        throw std::runtime_error("Use a loopback address for the system proxy.");
    auto host = status.host == L"::1" ? L"[::1]" : status.host;
    wstring server;
    if (status.ports.http) server = std::format(L"http={0}:{1};https={0}:{1}", host, status.ports.http);
    if (status.ports.socks) {
        if (!server.empty()) server += L";";
        server += std::format(L"socks={}:{}", host, status.ports.socks);
    }
    ProxyOptions next{PROXY_TYPE_DIRECT | PROXY_TYPE_PROXY, server, bypass_patterns(bypass)};
    ProxyOptions before;
    before.access(false);
    JsonObject backup;
    if (active()) {
        backup = JsonObject::Parse(winrt::to_hstring(read_file(file)));
        if (before.flags != next.flags || before.server != string_field(backup, L"applied") ||
            before.bypass != string_field(backup, L"exceptions"))
            throw std::runtime_error("Windows proxy settings changed elsewhere. Turn off Clashy’s proxy first.");
        if (before.server == next.server && before.bypass == next.bypass) return;
    } else {
        if (before.server == next.server && (before.flags & PROXY_TYPE_PROXY))
            before.flags = (before.flags & ~PROXY_TYPE_PROXY) | PROXY_TYPE_DIRECT;
        backup.SetNamedValue(L"flags", JsonValue::CreateNumberValue(before.flags));
        put(backup, L"server", before.server);
        put(backup, L"bypass", before.bypass);
    }
    auto prior = active() ? json(backup) : std::string{};
    put(backup, L"applied", next.server);
    put(backup, L"exceptions", next.bypass);
    write_file(file, json(backup));
    try { next.access(true); }
    catch (...) {
        if (!prior.empty()) write_file(file, prior);
        else restore();
        throw;
    }
}

void SystemProxy::restore() {
    if (!active()) return;
    auto backup = JsonObject::Parse(winrt::to_hstring(read_file(file)));
    ProxyOptions current;
    current.access(false);
    // Restore the endpoint and the bypass list independently, preserving external edits.
    bool endpoint = current.flags == (PROXY_TYPE_DIRECT | PROXY_TYPE_PROXY) &&
                    current.server == string_field(backup, L"applied");
    bool exceptions = current.bypass == string_field(backup, L"exceptions");
    if (endpoint) {
        current.flags = static_cast<DWORD>(backup.GetNamedNumber(L"flags"));
        current.server = string_field(backup, L"server");
    }
    if (exceptions) current.bypass = string_field(backup, L"bypass");
    if (endpoint || exceptions) current.access(true);
    fs::remove(file);
}
}
