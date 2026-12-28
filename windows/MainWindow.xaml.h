#pragma once
#include "MainWindow.g.h"
#include "WorkspaceView.xaml.h"
#include "Tray.hpp"
#include <clashy/desktop/client.hpp>

namespace winrt::Clashy::implementation {
struct MainWindow : MainWindowT<MainWindow> {
    MainWindow();
    void launch(clashy::Client::Launch action);

private:
    friend struct WorkspaceView;
    HWND hwnd{};
    Tray tray;
    UINT taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    bool quitting{}, finished{}, minimized_launch{}, loaded{};
    int pending = 1;
    uint64_t generation{};
    std::wstring error;
    clashy::State state;
    WorkspacePreferences preferences;
    com_ptr<WorkspaceView> workspace;
    std::unique_ptr<clashy::Client> client;

    void submit(clashy::Client::Job action);
    void toggle_tun();
    void receive(clashy::Update update);
    void observe();
    void show_window();
    void unload_workspace();
    void tray_action(Tray::Choice const& choice);
    static LRESULT CALLBACK window_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
};
}

namespace winrt::Clashy::factory_implementation {
struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {};
}
