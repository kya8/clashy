#include "pch.h"
#include <clashy/desktop/client.hpp>
#include "Core.hpp"
#include <shlobj.h>
#include <winsvc.h>

namespace clashy {
fs::path settings_path() { return data_path() / L"settings.json"; }
fs::path proxy_path() { return data_path() / L"proxy-backup.json"; }
fs::path subscription_path() { return data_path() / L"subscriptions"; }
TunHelper tun_helper_status() {
    using Service = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;
    Service manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
    if (!manager) return {};
    constexpr auto name = L"ClashyTun";
    Service service(OpenServiceW(manager.get(), name, SERVICE_QUERY_STATUS), CloseServiceHandle);
    if (!service) return {};
    constexpr auto prefix = L"Clashy TUN Helper "sv;
    wchar_t display[257]{};
    DWORD size = std::size(display);
    if (!GetServiceDisplayNameW(manager.get(), name, display, &size) || !wstring_view(display).starts_with(prefix))
        return {true, {}};
    return {true, display + prefix.size()};
}
fs::path native_path(wstring const& path) { return path; }
bool is_executable(fs::path const& path) { std::error_code ec; return fs::is_regular_file(path, ec); }
std::string utf8(wstring const& s) { return winrt::to_string(s); }

wstring error_text() {
    try { throw; }
    catch (winrt::hresult_error const& e) { return wstring(e.message()); }
    catch (std::exception const& e) { return wstring(winrt::to_hstring(e.what())); }
    catch (...) { return L"Unexpected error."; }
}

void reveal_file(fs::path const& file) {
    PIDLIST_ABSOLUTE item{};
    winrt::check_hresult(SHParseDisplayName(file.c_str(), nullptr, &item, 0, nullptr));
    std::unique_ptr<std::remove_pointer_t<PIDLIST_ABSOLUTE>, decltype(&ILFree)> pidl(item, ILFree);
    winrt::check_hresult(SHOpenFolderAndSelectItems(item, 0, nullptr, 0));
}

ClientThread::ClientThread() { winrt::init_apartment(); }
ClientThread::~ClientThread() { winrt::uninit_apartment(); }

class ClientEvents final : public EventLoop {
    Core& core;
    winrt::handle wake{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    static constexpr std::array names{L"Local\\Clashy.OpenWorkspace", L"Local\\Clashy.Rule",
            L"Local\\Clashy.Global", L"Local\\Clashy.Direct", L"Local\\Clashy.ProxyOn", L"Local\\Clashy.ProxyOff"};
    std::array<winrt::handle, names.size()> signals;

public:
    explicit ClientEvents(Core& c) : core(c) { winrt::check_bool(bool(wake)); }

    bool primary(Launch launch) override {
        bool secondary{};
        for (size_t i = 0; i < signals.size(); ++i) {
            auto event = CreateEventW(nullptr, FALSE, FALSE, names[i]);
            if (!i) secondary = GetLastError() == ERROR_ALREADY_EXISTS;
            winrt::check_bool(event != nullptr);
            signals[i].attach(event);
        }
        if (launch > Launch::open || (secondary && launch == Launch::open))
            SetEvent(signals.at(static_cast<size_t>(launch)).get());
        return !secondary;
    }

    void notify() override { SetEvent(wake.get()); }
    bool exited() override { return WaitForSingleObject(core.process(), 0) == WAIT_OBJECT_0; }

    std::optional<Launch> wait(std::chrono::milliseconds delay) override {
        auto timeout = delay.count() < 0 ? INFINITE : static_cast<DWORD>(delay.count());
        std::array<HANDLE, names.size() + 3> handles{wake.get()};
        for (size_t i = 0; i < signals.size(); ++i) handles[i + 1] = signals[i].get();
        auto count = static_cast<DWORD>(names.size() + 1);
        if (auto process = core.process()) handles[count++] = process;
        if (auto tunnel = core.tun_event()) handles[count++] = tunnel;
        auto result = WaitForMultipleObjects(count, handles.data(), FALSE, timeout);
        if (result == WAIT_FAILED) winrt::throw_last_error();
        if (result >= WAIT_OBJECT_0 + 1 && result <= WAIT_OBJECT_0 + signals.size()) {
            return static_cast<Launch>(result - WAIT_OBJECT_0 - 1);
        }
        return {};
    }
};

Services make_services() {
    auto core = std::make_unique<Core>();
    auto events = std::make_unique<ClientEvents>(*core);
    return {std::move(core), std::move(events)};
}
}
