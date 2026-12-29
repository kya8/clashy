#pragma once

#include <windows.h>
#include <functional>
#include <shellapi.h>
#include <clashy/desktop/model.hpp>

inline constexpr std::array icon_files{L"Scout.png", L"Summit.png", L"Crest.png", L"Tidepool.png"};

class Tray {
public:
    static constexpr UINT message = WM_APP + 1;
    enum Command : UINT { open = 1, settings, core, proxy, tun, quit, mode, profile, target };

    Tray() = default;
    Tray(Tray const&) = delete;
    Tray& operator=(Tray const&) = delete;
    ~Tray() {
        remove();
        if (app_icon) DestroyIcon(app_icon);
        if (status_icon) DestroyIcon(status_icon);
    }

    bool installed() const { return added; }
    void remove() {
        if (added) Shell_NotifyIconW(NIM_DELETE, &data);
        added = false;
    }

    void update(HWND window, clashy::State const& state) {
        auto const& preferences = state.settings.preferences;
        bool running = state.running, enabled = state.proxy;
        int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem());
        IconKey key{preferences.icon, size, running, enabled, state.tun_active()};
        if (key != last_key) change_icon(window, key);
        if (!preferences.show_tray) return remove();
        data.hWnd = window;
        data.uID = 1;
        data.uCallbackMessage = message;
        data.uFlags = NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP | NIF_ICON;
        data.hIcon = status_icon ? status_icon : LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
        wcscpy_s(data.szTip, !running ? (enabled ? L"Clashy · Stopped · Proxy on" : L"Clashy · Stopped") :
                            enabled ? L"Clashy · Running · Proxy on" : L"Clashy · Running · Proxy off");
        if (running) wcscat_s(data.szTip, state.tun ? L" · TUN on" : L" · TUN off");
        if (added && Shell_NotifyIconW(NIM_MODIFY, &data)) return;
        added = Shell_NotifyIconW(NIM_ADD, &data);
        if (added) {
            data.uVersion = NOTIFYICON_VERSION_4;
            if (!Shell_NotifyIconW(NIM_SETVERSION, &data)) remove();
        }
    }

    bool notify(clashy::Update::Notice kind, std::wstring const& error) {
        if (!added) return false;
        auto info = data;
        info.uFlags = NIF_INFO;
        info.dwInfoFlags = NIIF_WARNING;
        bool exited = kind == clashy::Update::Notice::core_exit;
        bool tunnel = kind == clashy::Update::Notice::tun;
        wcscpy_s(info.szInfoTitle, tunnel ? L"TUN is off" : exited ? L"Clash exited unexpectedly" : L"Subscription refresh failed");
        wcsncpy_s(info.szInfo, exited || tunnel ? error.c_str() : L"See Subscriptions for details.", _TRUNCATE);
        notification_page = tunnel ? L"Settings" : exited ? L"Logs" : L"Subscriptions";
        return Shell_NotifyIconW(NIM_MODIFY, &info);
    }

    std::wstring notification_page;
    void populate(HMENU popup) { if (on_open) on_open(popup); }

    struct Choice {
        UINT command{};
        std::wstring key, value;
        int index{};
    };

    Choice menu(POINT point, clashy::State const& state, bool busy) {
        if (on_open) return {};
        HMENU menu = CreatePopupMenu();
        if (!menu) return {};
        auto available = busy ? MF_GRAYED : MF_STRING;
        auto live = state.running ? available : MF_GRAYED;
        AppendMenuW(menu, MF_GRAYED, 0, data.szTip);
        if (auto current = state.settings.current()) AppendMenuW(menu, MF_GRAYED, 0, current->name.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, open, L"Open Clashy");
        SetMenuDefaultItem(menu, open, FALSE);
        AppendMenuW(menu, MF_STRING, settings, L"Settings…");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, state.settings.current() && state.binary_available ? available : MF_GRAYED, core,
                    state.running ? L"Stop Clash" : L"Start Clash");
        AppendMenuW(menu, state.proxy || state.running ? available : MF_GRAYED, proxy,
                    state.proxy ? L"Turn Off System Proxy" : L"Turn On System Proxy");
        bool tun_on = state.tun;
        AppendMenuW(menu, state.tun_transition.empty() ? live : MF_GRAYED, tun,
                    tun_on ? L"Turn Off TUN" : L"Turn On TUN");

        // The menu pumps messages. Keep its command identities independent of
        // any controller updates that arrive before the user picks an item.
        std::vector<Choice> choices;
        auto submenu = [](HMENU parent, PCWSTR name, UINT flags) {
            HMENU sub = CreatePopupMenu();
            if (sub && !AppendMenuW(parent, flags | MF_POPUP, reinterpret_cast<UINT_PTR>(sub), name)) {
                DestroyMenu(sub);
                return HMENU{};
            }
            return sub;
        };
        auto add = [&](HMENU parent, std::wstring name, bool checked, Choice choice) {
            if (!parent) return;
            for (size_t i = 0; (i = name.find(L'&', i)) != name.npos; i += 2) name.insert(i, 1, L'&');
            choices.push_back(std::move(choice));
            AppendMenuW(parent, checked ? MF_CHECKED : MF_STRING, 9 + choices.size(), name.c_str());
        };
        auto modes = submenu(menu, L"Routing Mode", live);
        for (int i = 0; i < static_cast<int>(clashy::modes.size()); ++i)
            add(modes, std::wstring(clashy::modes[i]), i == state.status.mode, {mode, {}, {}, i});
        auto profiles = submenu(menu, L"Subscriptions", state.settings.current() ? available : MF_GRAYED);
        for (auto const& sub : state.settings.subscriptions)
            add(profiles, sub.name, sub.id == state.settings.active, {profile, sub.id});
        std::map<HMENU, std::wstring> deferred;
        auto selectable = std::ranges::any_of(state.proxies.groups, &clashy::Group::manual);
        auto groups = submenu(menu, L"Proxies", selectable ? live : MF_GRAYED);
        for (auto const& group : state.proxies.groups) {
            if (!group.manual() || !groups) continue;
            if (auto items = submenu(groups, group.name.c_str(), group.targets.empty() ? MF_GRAYED : live)) {
                AppendMenuW(items, MF_GRAYED, 0, L"No available targets");
                deferred.emplace(items, group.name);
            }
        }
        // Populate just the group being opened. Large subscriptions can
        // contain the same hundreds of targets in many different groups.
        on_open = [&](HMENU popup) {
            auto found = deferred.find(popup);
            if (found == deferred.end()) return;
            auto group = std::ranges::find(state.proxies.groups, found->second, &clashy::Group::name);
            deferred.erase(found);
            if (group == state.proxies.groups.end() || group->targets.empty()) return;
            DeleteMenu(popup, 0, MF_BYPOSITION);
            for (auto const& name : group->targets)
                add(popup, name, name == group->target, {target, group->name, name});
        };
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, quit, L"Quit Clashy");
        SetForegroundWindow(data.hWnd);
        UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                      point.x, point.y, 0, data.hWnd, nullptr);
        on_open = {};
        DestroyMenu(menu);
        PostMessageW(data.hWnd, WM_NULL, 0, 0);
        if (command == tun && state.tun != tun_on) return {};
        if (command >= 10 && command - 10 < choices.size()) return choices[command - 10];
        return {command};
    }

private:
    NOTIFYICONDATAW data{sizeof(NOTIFYICONDATAW)};
    bool added = false;
    struct IconKey {
        int index = -1, size{};
        bool running{}, proxy{}, tun{};
        bool operator==(IconKey const&) const = default;
    };
    IconKey last_key;
    std::function<void(HMENU)> on_open;
    HICON app_icon{}, status_icon{};
    void change_icon(HWND window, IconKey key);
};
