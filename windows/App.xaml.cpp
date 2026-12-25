#include "pch.h"
#include <memory>
#include "App.xaml.h"
#include "MainWindow.xaml.h"
#include "App.xaml.g.hpp"
#include "XamlTypeInfo.g.cpp"
#include "XamlMetaDataProvider.g.cpp"

namespace winrt::Clashy::implementation {
App::App() {
    InitializeComponent();
}

void App::OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&) {
    int count{};
    std::unique_ptr<LPWSTR, decltype(&LocalFree)> args{
        CommandLineToArgvW(GetCommandLineW(), &count), &LocalFree};
    using Launch = clashy::Client::Launch;
    auto action = Launch::open;
    if (args && count > 1) {
        std::wstring_view option(args.get()[1]);
        std::wstring_view value = count == 3 ? args.get()[2] : L"";
        if (option == L"--minimized" && count == 2) action = Launch::minimized;
        else if (option == L"--mode" && value == L"rule") action = Launch::rule;
        else if (option == L"--mode" && value == L"global") action = Launch::global;
        else if (option == L"--mode" && value == L"direct") action = Launch::direct;
        else if (option == L"--system-proxy" && value == L"on") action = Launch::proxy_on;
        else if (option == L"--system-proxy" && value == L"off") action = Launch::proxy_off;
        else {
            MessageBoxW(nullptr, L"Clashy.exe [--minimized | --mode rule|global|direct | --system-proxy on|off]",
                        L"Clashy", MB_ICONINFORMATION);
            Exit();
            return;
        }
    }

    auto main = make_self<MainWindow>();
    window = main.as<Microsoft::UI::Xaml::Window>();
    main->launch(action);
}
}
