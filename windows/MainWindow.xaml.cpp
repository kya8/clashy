#include "pch.h"
#include "MainWindow.xaml.h"
#include "MainWindow.g.cpp"
#include "MainWindow.xaml.g.hpp"

#include <windowsx.h>

namespace winrt::Clashy::implementation {
using namespace Microsoft::UI::Xaml;
using clashy::Client;

MainWindow::MainWindow() {
    InitializeComponent();
    check_hresult(m_inner.as<::IWindowNative>()->get_WindowHandle(&hwnd));
    auto dpi = GetDpiForWindow(hwnd);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    AppWindow().Resize({std::min(MulDiv(1120, dpi, 96), int(work.right - work.left)),
                        std::min(MulDiv(720, dpi, 96), int(work.bottom - work.top))});
    check_bool(SetWindowSubclass(hwnd, window_proc, 1, reinterpret_cast<DWORD_PTR>(this)));
}

void MainWindow::launch(Client::Launch action) {
    minimized_launch = action != Client::Launch::open;
    client = std::make_unique<Client>([weak = get_weak(), queue = DispatcherQueue()](clashy::Update update) {
        queue.TryEnqueue([weak, update = std::move(update)]() mutable {
            if (auto self = weak.get()) self->receive(std::move(update));
        });
    }, action);
}

void MainWindow::submit(Client::Job action) {
    if (quitting) return;
    ++pending;
    error.clear();
    if (workspace) workspace->update_busy();
    client->submit(std::move(action));
}

void MainWindow::toggle_tun() {
    if (pending || !state.running || !state.tun_transition.empty()) return;
    if (state.tun || state.tun_helper_installed) return submit(Client::set_tun(!state.tun));
    auto consent = MessageBoxW(hwnd,
        L"Install the Clashy helper and turn on TUN?\n\n"
        L"Windows will ask for administrator approval to install the service. "
        L"The Clash core will keep running under your account.",
        L"Set up TUN", MB_YESNO | MB_ICONQUESTION);
    if (consent == IDYES) {
        submit([](Client::Worker& worker) {
            Client::manage_tun(true)(worker);
            Client::set_tun(true)(worker);
        });
    } else if (workspace) workspace->update_status();
}

void MainWindow::receive(clashy::Update update) {
    if (update.shutdown) {
        if (!update.error.empty()) MessageBoxW(hwnd, update.error.c_str(), L"Clashy", MB_ICONWARNING);
        finished = true;
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        return;
    }
    if (update.confirm_quit) {
        if (MessageBoxW(hwnd, (update.error + L"\n\nQuit anyway? Apps using the proxy may lose connectivity.").c_str(),
            L"Clashy could not finish shutting down", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) == IDYES) {
            client->shutdown(true);
        } else {
            quitting = false;
            client->resume();
            tray.update(hwnd, state);
            show_window();
        }
        return;
    }
    if (update.completed) --pending;
    bool failed = !update.error.empty() && (update.state || update.generation == generation);
    if (failed) error = std::move(update.error);
    // Quit can still be cancelled. Retain completed work without restoring
    // the tray or opening a window while the shutdown decision is pending.
    if (quitting) {
        if (update.state) state = std::move(*update.state);
        return;
    }
    if (update.open) show_window();
    if (update.state) {
        bool options_changed = workspace && state.settings.options != update.state->settings.options;
        state = std::move(*update.state);
        tray.update(hwnd, state);
        if (workspace) workspace->update_status(update.completed, failed, options_changed);
        if (!loaded) {
            loaded = true;
            auto const& p = state.settings.preferences;
            auto first = std::ranges::find_if(p.sidebar, [&](auto const& name) { return !p.hidden.contains(name); });
            if (first != p.sidebar.end()) preferences.page = *first;
            if (!minimized_launch && !p.minimized) show_window();
        }
        if (!tray.installed() && !workspace && !IsIconic(hwnd)) show_window();
    }
    if (failed) {
        if (update.notice != clashy::Update::Notice::none) {
            if (!tray.notify(update.notice, error) && !workspace) show_window();
        } else if (!workspace && update.completed) show_window();
        if (workspace) workspace->update_busy();
    }
    if (workspace && update.generation == generation) workspace->display(std::move(update));
}

void MainWindow::observe() {
    if (!client) return;
    bool live = workspace && !quitting && IsWindowVisible(hwnd) && !IsIconic(hwnd);
    std::wstring page = live ? preferences.page : L"";
    if (page == preferences.observed) return;
    preferences.observed = page;
    generation = client->observe(clashy::monitor_for(page), {std::wstring(preferences.rule_filter)});
}

void MainWindow::show_window() {
    // Defer the backdrop and custom title bar until the first visible window.
    if (!SystemBackdrop()) {
        ExtendsContentIntoTitleBar(true);
        SystemBackdrop(Media::MicaBackdrop{});
    }
    if (!workspace) {
        workspace = make_self<WorkspaceView>(*this);
        Content(workspace.as<UIElement>());
        SetTitleBar(workspace->DragRegion());
    }
    Activate();
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
    observe();
}

void MainWindow::unload_workspace() {
    if (!workspace) return;
    workspace->detach();
    SetTitleBar(nullptr);
    Content(nullptr);
    workspace = nullptr;
    observe();
}

void MainWindow::tray_action(Tray::Choice const& choice) {
    switch (choice.command) {
    case Tray::open: show_window(); break;
    case Tray::settings:
        preferences.page = L"Settings";
        if (workspace) workspace->Nav().SelectedItem(workspace->Settings());
        show_window();
        break;
    case Tray::core: submit(Client::toggle_core()); break;
    case Tray::proxy: submit(Client::toggle_proxy()); break;
    case Tray::tun: toggle_tun(); break;
    case Tray::mode: submit(Client::set_mode(choice.index)); break;
    case Tray::profile: submit(Client::activate(choice.key)); break;
    case Tray::target: submit(Client::select(choice.key, choice.value)); break;
    case Tray::quit:
        quitting = true;
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        break;
    }
}

LRESULT CALLBACK MainWindow::window_proc(HWND window, UINT msg, WPARAM w, LPARAM l,
                                         UINT_PTR subclass, DWORD_PTR context) {
    auto& self = *reinterpret_cast<MainWindow*>(context);
    switch (msg) {
    case WM_GETMINMAXINFO: {
        int dpi = GetDpiForWindow(window);
        auto limits = reinterpret_cast<MINMAXINFO*>(l);
        limits->ptMinTrackSize = {MulDiv(840, dpi, 96), MulDiv(560, dpi, 96)};
        return 0;
    }
    case WM_CLOSE:
        if (self.finished) break;
        if (!self.quitting && self.tray.installed() && self.state.settings.preferences.close_to_tray) {
            if (self.state.settings.preferences.hide_taskbar) self.AppWindow().Hide();
            else ShowWindow(window, SW_MINIMIZE);
            self.unload_workspace();
            return 0;
        }
        self.quitting = true;
        self.AppWindow().Hide();
        self.unload_workspace();
        self.tray.remove();
        self.client->shutdown();
        return 0;
    case WM_NCDESTROY:
        RemoveWindowSubclass(window, window_proc, subclass);
        break;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED && self.loaded && !self.quitting && !self.workspace && IsWindowVisible(window))
            self.show_window();
        break;
    case WM_WINDOWPOSCHANGED:
        if (self.workspace && !self.quitting) self.observe();
        break;
    case WM_INITMENUPOPUP:
        self.tray.populate(reinterpret_cast<HMENU>(w));
        break;
    case Tray::message:
        if (!self.loaded || self.quitting) return 0;
        switch (LOWORD(l)) {
        case NIN_BALLOONUSERCLICK:
            if (!self.tray.notification_page.empty()) {
                self.preferences.page = self.tray.notification_page;
                self.show_window();
                if (self.tray.notification_page == L"Settings") self.workspace->open_tun_settings();
                else self.workspace->Nav().SelectedItem(self.workspace->FindName(self.preferences.page));
            }
            break;
        case NIN_SELECT:
        case NIN_KEYSELECT:
            self.show_window();
            break;
        case WM_CONTEXTMENU:
            self.tray_action(self.tray.menu({GET_X_LPARAM(w), GET_Y_LPARAM(w)}, self.state, self.pending != 0));
            break;
        }
        return 0;
    default:
        if (msg == self.taskbar_created && self.loaded && !self.quitting) {
            self.tray.remove();
            self.tray.update(window, self.state);
            if (!self.tray.installed()) self.show_window();
        }
    }
    return DefSubclassProc(window, msg, w, l);
}
}
