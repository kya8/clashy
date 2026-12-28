#include "pch.h"
#include "Core.hpp"
#include <clashy/configuration.hpp>
#include <clashy/network.hpp>
#include <bcrypt.h>
#include <winhttp.h>
#include <winsvc.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

namespace clashy {
using namespace std::chrono_literals;
using std::runtime_error;
using winrt::check_bool;
using winrt::to_hstring;
using winrt::to_string;

wstring random_id() {
    std::array<unsigned char, 16> bytes{};
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) throw runtime_error("Random generator unavailable.");
    wstring id;
    for (auto b : bytes) id += std::format(L"{:02x}", b);
    return id;
}

namespace {
using HttpHandle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
HttpHandle http_handle(HINTERNET handle) {
    check_bool(handle != nullptr);
    return HttpHandle(handle, WinHttpCloseHandle);
}

std::string http(wstring const& host, uint16_t port, wstring const& path, bool tls, PCWSTR verb,
                 wstring const& secret = {}, std::string_view body = {}, bool directly = true, int timeout = 3500) {
    auto access = directly ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
    auto session = http_handle(WinHttpOpen(L"clashy/0.1 (Clash)", access,
                                           WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    check_bool(WinHttpSetTimeouts(session.get(), timeout, timeout, timeout, timeout));
    auto server = http_handle(WinHttpConnect(session.get(), host.c_str(), port, 0));
    auto request = http_handle(WinHttpOpenRequest(server.get(), verb, path.c_str(), nullptr, nullptr, nullptr,
        (tls ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_ESCAPE_DISABLE));
    DWORD features = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!secret.empty()) features |= WINHTTP_DISABLE_REDIRECTS;
    check_bool(WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &features, sizeof(features)));
    DWORD decode = WINHTTP_DECOMPRESSION_FLAG_GZIP | WINHTTP_DECOMPRESSION_FLAG_DEFLATE;
    check_bool(WinHttpSetOption(request.get(), WINHTTP_OPTION_DECOMPRESSION, &decode, sizeof(decode)));
    wstring headers;
    if (!secret.empty()) headers = L"Authorization: Bearer " + secret + L"\r\nContent-Type: application/json\r\n";
    auto length = static_cast<DWORD>(body.size());
    check_bool(WinHttpSendRequest(request.get(), headers.c_str(), static_cast<DWORD>(headers.size()),
                                  const_cast<char*>(body.data()), length, length, 0));
    check_bool(WinHttpReceiveResponse(request.get(), nullptr));
    DWORD code{}, size = sizeof(code);
    check_bool(WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                   nullptr, &code, &size, nullptr));
    if (code < 200 || code >= 300)
        throw runtime_error(std::format("{} returned HTTP {}.", secret.empty() ? "Subscription" : "Clash", code));
    std::string data;
    char block[16384];
    auto deadline = std::chrono::steady_clock::now() + 30s;
    do {
        check_bool(WinHttpReadData(request.get(), block, sizeof(block), &size));
        if (secret.empty() && data.size() + size > 16 * 1024 * 1024)
            throw runtime_error("Subscription exceeds 16 MiB.");
        if (data.size() + size > 32 * 1024 * 1024) throw runtime_error("Response exceeds 32 MiB.");
        data.append(block, size);
        if (std::chrono::steady_clock::now() > deadline) throw runtime_error("Request timed out.");
    } while (size);
    return data;
}

wstring escape(wstring_view value) {
    return wstring(to_hstring(url_component(to_string(value))));
}

uint16_t reserve_port() {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) throw runtime_error("Cannot initialize Winsock.");
    struct Socket {
        SOCKET value = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ~Socket() { closesocket(value); WSACleanup(); }
    } socket;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int length = sizeof(addr);
    if (::bind(socket.value, reinterpret_cast<sockaddr*>(&addr), length) ||
        getsockname(socket.value, reinterpret_cast<sockaddr*>(&addr), &length))
        throw runtime_error("No local controller port available.");
    return ntohs(addr.sin_port);
}

std::vector<wchar_t> environment() {
    std::unique_ptr<wchar_t, decltype(&FreeEnvironmentStringsW)> block(
        GetEnvironmentStringsW(), FreeEnvironmentStringsW);
    check_bool(block != nullptr);
    std::vector<wchar_t> result;
    for (auto p = block.get(); *p; p += wcslen(p) + 1) {
        if (!_wcsnicmp(p, L"CLASHY_TUN=", 11) || !_wcsnicmp(p, L"CLASH_", 6) || !_wcsnicmp(p, L"SAFE_PATHS=", 11) ||
            !_wcsnicmp(p, L"SKIP_SAFE_PATH_CHECK=", 21)) continue;
        result.insert(result.end(), p, p + wcslen(p) + 1);
    }
    constexpr wchar_t protocol[] = L"CLASHY_TUN=1";
    result.insert(result.end(), std::begin(protocol), std::end(protocol));
    result.push_back(0);
    return result;
}

struct ChildAttributes {
    std::vector<BYTE> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list{};
    ChildAttributes() {
        SIZE_T size{};
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        storage.resize(size);
        list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        check_bool(InitializeProcThreadAttributeList(list, 1, 0, &size));
    }
    ~ChildAttributes() { DeleteProcThreadAttributeList(list); }
};
}

static std::string download(wstring const& source, bool directly) {
    auto local_file = [](fs::path const& path) {
        std::error_code error;
        if (!path.is_absolute() || !fs::is_regular_file(path, error))
            throw runtime_error("The subscription file is missing or cannot be read.");
        if (fs::file_size(path) > 16 * 1024 * 1024) throw runtime_error("Subscription exceeds 16 MiB.");
        return read_file(path);
    };
    if (!_wcsnicmp(source.c_str(), L"file:", 5)) {
        if (_wcsnicmp(source.c_str(), L"file://", 7) || source.find_first_of(L"?#") != source.npos)
            throw runtime_error("Enter a local file URL such as file:///C:/config.yaml.");
        winrt::Windows::Foundation::Uri uri(source);
        if ((!uri.Host().empty() && uri.Host() != L"localhost") || !uri.UserName().empty() || !uri.Password().empty())
            throw runtime_error("Choose a local file or use an HTTP(S) URL.");
        auto path = wstring(winrt::Windows::Foundation::Uri::UnescapeComponent(uri.Path()));
        if (path.starts_with(L"/")) path.erase(0, 1);
        if (!fs::path(path).is_absolute()) throw runtime_error("Invalid file URL.");
        return local_file(path);
    }
    if (fs::path(source).is_absolute()) return local_file(source);
    URL_COMPONENTS url{};
    url.dwStructSize = sizeof(url);
    url.dwHostNameLength = url.dwUrlPathLength = url.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(source.c_str(), 0, 0, &url) || !url.dwHostNameLength ||
        (url.nScheme != INTERNET_SCHEME_HTTP && url.nScheme != INTERNET_SCHEME_HTTPS))
        throw runtime_error("Choose a YAML file or enter an HTTP(S) subscription URL.");
    wstring path = url.dwUrlPathLength ? wstring(url.lpszUrlPath, url.dwUrlPathLength) : L"/";
    if (url.dwExtraInfoLength) path.append(url.lpszExtraInfo, url.dwExtraInfoLength);
    if (auto hash = path.find(L'#'); hash != wstring::npos) path.erase(hash);
    return http(wstring(url.lpszHostName, url.dwHostNameLength), url.nPort, path,
                url.nScheme == INTERNET_SCHEME_HTTPS, L"GET", {}, {}, directly, 20000);
}

std::string fetch(wstring const& source, bool directly) {
    auto data = download(source, directly);
    if (data.size() > 16 * 1024 * 1024) throw runtime_error("Subscription exceeds 16 MiB.");
    if (data.empty() || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data.data(), static_cast<int>(data.size()), nullptr, 0))
        throw runtime_error("The subscription must contain UTF-8 YAML.");
    return data;
}

void Core::record(wstring line) {
    std::scoped_lock lock(log_mutex);
    if (line.size() > 4096) line.resize(4096);
    SYSTEMTIME now{};
    GetLocalTime(&now);
    history.push_back(std::format(L"{:02}:{:02}:{:02}  {}", now.wHour, now.wMinute, now.wSecond, line));
    if (history.size() > 1000) history.pop_front();
}

void Core::read_logs(HANDLE pipe) {
    winrt::handle stream(pipe);
    char buf[8192];
    DWORD n{};
    std::string line;
    while (ReadFile(pipe, buf, sizeof(buf), &n, nullptr) && n) {
        for (DWORD i = 0; i < n; ++i) {
            if (buf[i] == '\n') {
                if (!line.empty()) record(wstring(to_hstring(line)));
                line.clear();
            } else if (buf[i] != '\r' && line.size() < 65536) line += buf[i];
        }
    }
    if (!line.empty()) record(wstring(to_hstring(line)));
}

std::vector<wstring> Core::logs() {
    std::scoped_lock lock(log_mutex);
    return {history.begin(), history.end()};
}

void Core::clear_logs() {
    std::scoped_lock lock(log_mutex);
    history.clear();
}

void manage_tun_helper(bool install) {
    auto helper = bundled_core().parent_path().parent_path() / L"Tun" / L"ClashyTun.exe";
    if (!fs::is_regular_file(helper)) throw runtime_error("The Clashy TUN installer is missing.");
    auto args = install ? std::format(L"install {}", GetCurrentProcessId()) : wstring(L"remove");
    SHELLEXECUTEINFOW action{sizeof(action)};
    action.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    action.lpVerb = L"runas";
    action.lpFile = helper.c_str();
    action.lpParameters = args.c_str();
    action.nShow = SW_HIDE;
    check_bool(ShellExecuteExW(&action));
    winrt::handle installer(action.hProcess);
    DWORD code{};
    if (!installer || WaitForSingleObject(installer.get(), INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(installer.get(), &code) || code != 0)
        throw runtime_error("The TUN helper installer did not complete. Check administrator permissions.");
}

struct Core::TunSession {
    // One overlapped read remains pending while the session is active.
    // The worker waits on its event alongside the core process.
    winrt::handle pipe, event;
    OVERLAPPED monitor{};
    BYTE notification{};

    TunSession(DWORD pid, std::stop_token cancellation) {
        using Service = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;
        Service manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
        Service service(OpenServiceW(manager.get(), L"ClashyTun", SERVICE_QUERY_STATUS | SERVICE_START),
                        CloseServiceHandle);
        if (!service) throw runtime_error("Install or update the helper in Settings > TUN.");
        if (!StartServiceW(service.get(), 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
            throw runtime_error("Could not start the TUN helper. Update it in Settings > TUN.");
        auto deadline = std::chrono::steady_clock::now() + 10s;
        while (!cancellation.stop_requested() && std::chrono::steady_clock::now() < deadline) {
            SERVICE_STATUS_PROCESS status{};
            DWORD bytes{};
            check_bool(QueryServiceStatusEx(service.get(), SC_STATUS_PROCESS_INFO,
                       reinterpret_cast<BYTE*>(&status), sizeof(status), &bytes));
            if (status.dwCurrentState == SERVICE_STOPPED) break;
            if (status.dwCurrentState == SERVICE_RUNNING) {
                constexpr DWORD access = (FILE_GENERIC_READ | FILE_GENERIC_WRITE) & ~FILE_CREATE_PIPE_INSTANCE;
                auto file = CreateFileW(LR"(\\.\pipe\Clashy.Tun.1)", access,
                                        0, nullptr, OPEN_EXISTING,
                                        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
                if (file != INVALID_HANDLE_VALUE) {
                    pipe.attach(file);
                    ULONG remote{};
                    if (!GetNamedPipeServerProcessId(file, &remote) || remote != status.dwProcessId)
                        throw runtime_error("The TUN helper could not be authenticated.");
                    exchange(&pid, sizeof(pid), 1, cancellation);
                    return;
                }
            }
            std::this_thread::sleep_for(50ms);
        }
        throw runtime_error("The TUN helper is busy or unavailable. Check its installation.");
    }

    ~TunSession() {
        if (monitor.hEvent) {
            CancelIoEx(pipe.get(), &monitor);
            DWORD bytes{};
            GetOverlappedResult(pipe.get(), &monitor, &bytes, TRUE);
        }
    }

    void exchange(void* message, DWORD length, BYTE expected, std::stop_token cancellation) {
        winrt::handle done(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        check_bool(bool(done));
        auto transfer = [&](bool read, void* data, DWORD size) {
            OVERLAPPED operation{};
            operation.hEvent = done.get();
            DWORD bytes{};
            bool started = read ? ReadFile(pipe.get(), data, size, &bytes, &operation) :
                                  WriteFile(pipe.get(), data, size, &bytes, &operation);
            if (!started && GetLastError() == ERROR_IO_PENDING) {
                std::stop_callback cancel(cancellation, [&] { CancelIoEx(pipe.get(), &operation); });
                if (WaitForSingleObject(done.get(), 15000) != WAIT_OBJECT_0)
                    CancelIoEx(pipe.get(), &operation);
                started = GetOverlappedResult(pipe.get(), &operation, &bytes, TRUE);
            }
            if (!started || bytes != size)
                throw runtime_error(expected == 1
                    ? "The TUN helper rejected this copy of Clashy. Update the helper in Settings > TUN."
                    : "The TUN helper could not apply the network settings. Check Logs and TUN settings.");
        };
        transfer(false, message, length);
        BYTE reply{};
        transfer(true, &reply, 1);
        if (reply != expected) throw runtime_error("Update the helper in Settings > TUN.");
    }

    void commit(bool tcp_forwarder, std::stop_token cancellation) {
        BYTE command = tcp_forwarder ? 3 : 2;
        exchange(&command, 1, 2, cancellation);
        event.attach(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        check_bool(bool(event));
        monitor.hEvent = event.get();
        if (ReadFile(pipe.get(), &notification, 1, nullptr, &monitor) || GetLastError() != ERROR_IO_PENDING)
            throw runtime_error("The TUN helper disconnected.");
    }
};

Core::Core() = default;
Core::~Core() { stop(); }

HANDLE Core::tun_event() const {
    return tunnel ? tunnel->event.get() : nullptr;
}

bool Core::tun_healthy() const {
    auto event = tun_event();
    return event && WaitForSingleObject(event, 0) == WAIT_TIMEOUT;
}

bool Core::tun_enabled() {
    return get(L"/configs").GetNamedObject(L"tun").GetNamedBoolean(L"enable");
}

void Core::enable_tun(std::stop_token cancellation) {
    if (get(L"/version").GetNamedNumber(L"clashy-tun", 0) != 1)
        throw runtime_error("This core lacks Clashy TUN protocol 1. Choose the bundled or another compatible core.");
    if (tun_enabled()) throw runtime_error("Clash already has an unmanaged TUN listener.");
    tunnel = std::make_unique<TunSession>(GetProcessId(child.get()), cancellation);
    request(L"/configs", L"PATCH", R"({"tun":{"enable":true}})", 15000);
    auto active = get(L"/configs").GetNamedObject(L"tun");
    if (!active.GetNamedBoolean(L"enable"))
        throw runtime_error("Clash could not open the TUN listener. Check Logs and TUN settings.");
    if (cancellation.stop_requested()) throw runtime_error("TUN startup cancelled.");
    auto stack = active.GetNamedString(L"stack");
    tunnel->commit(!_wcsicmp(stack.c_str(), L"system") || !_wcsicmp(stack.c_str(), L"mixed"), cancellation);
}

void Core::disable_tun() {
    if (!tunnel) return;
    tunnel.reset();
    request(L"/configs", L"PATCH", R"({"tun":{"enable":false}})");
    if (tun_enabled()) throw runtime_error("Clash could not disable the TUN listener.");
}

void Core::set_tun(bool enabled, std::stop_token cancellation) {
    if (enabled) {
        enable_tun(cancellation);
        tun_requested = true;
        return;
    }
    tun_requested = false;
    if (!pending_reload && child && WaitForSingleObject(child.get(), 0) == WAIT_TIMEOUT) {
        try {
            disable_tun();
            return;
        } catch (...) {
            record(L"Restarting Clash to recover ordinary proxy service.");
        }
    }
    close_child();
    launch(cancellation);
    pending_reload = false;
}

void Core::start(fs::path const& binary, fs::path const& directory, std::string_view source,
                 Settings const& settings, std::stop_token cancellation) {
    if (!binary.is_absolute() || !fs::is_regular_file(binary))
        throw runtime_error("Choose a Clash core executable in Clash settings.");
    fs::create_directories(directory);
    port = reserve_port();
    secret = random_id();
    running_config = compile(source, settings);
    binary_path = binary;
    working_directory = directory;
    launch(cancellation);
}

void Core::launch(std::stop_token cancellation) {
    auto const& binary = binary_path;
    auto const& directory = working_directory;
    auto const& config = running_config;

    // Pass configuration through stdin. The anonymous working file disappears
    // with the last handle, and the secret never appears on the command line.
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    auto file = CreateFileW((directory / random_id()).c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                            &security, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    check_bool(file != INVALID_HANDLE_VALUE);
    winrt::handle input(file);
    DWORD written{};
    check_bool(WriteFile(file, config.data(), static_cast<DWORD>(config.size()), &written, nullptr));
    if (written != config.size()) throw runtime_error("Could not prepare configuration.");
    check_bool(SetFilePointerEx(file, {}, nullptr, FILE_BEGIN));

    HANDLE read{}, write{};
    check_bool(CreatePipe(&read, &write, &security, 0));
    winrt::handle output(read), writer(write);
    check_bool(SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0));
    ChildAttributes attributes;
    HANDLE handles[]{file, write};
    check_bool(UpdateProcThreadAttribute(attributes.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                        handles, sizeof(handles), nullptr, nullptr));
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = file;
    startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = write;
    startup.lpAttributeList = attributes.list;
    job.attach(CreateJobObjectW(nullptr, nullptr));
    check_bool(bool(job));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    check_bool(SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)));

    auto command = L"\"" + binary.wstring() + L"\" -d . -f -";
    auto env = environment();
    PROCESS_INFORMATION info{};
    check_bool(CreateProcessW(binary.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
        env.data(), directory.c_str(), &startup.StartupInfo, &info));
    child.attach(info.hProcess);
    winrt::handle thread(info.hThread);
    try {
        check_bool(AssignProcessToJobObject(job.get(), child.get()));
        reader = std::jthread([this, pipe = std::move(output)]() mutable {
            try { read_logs(pipe.detach()); } catch (...) {}
        });
        writer.close();
        check_bool(ResumeThread(thread.get()) != static_cast<DWORD>(-1));
        auto deadline = std::chrono::steady_clock::now() + 45s;
        while (std::chrono::steady_clock::now() < deadline) {
            if (cancellation.stop_requested()) throw runtime_error("Clash startup was cancelled.");
            if (WaitForSingleObject(child.get(), 80) == WAIT_OBJECT_0)
                throw runtime_error("Clash exited during startup. Check Logs for details.");
            if (!owns_listener(port)) continue;
            try {
                get(L"/version");
                return;
            } catch (winrt::hresult_error const&) {}
        }
        throw runtime_error("The local Clash controller did not become ready.");
    } catch (...) {
        TerminateProcess(child.get(), 1);
        writer.close();
        close_child();
        throw;
    }
}

void Core::close_child() noexcept {
    tunnel.reset();
    job.close();
    if (child) WaitForSingleObject(child.get(), 3000);
    child.close();
    if (reader.joinable()) reader.join();
}

void Core::stop() noexcept {
    close_child();
    tun_requested = pending_reload = false;
    binary_path.clear();
    working_directory.clear();
    secret.clear();
    running_config = std::string{};
}

std::string Core::request(wstring const& path, PCWSTR verb, std::string_view body, int timeout) {
    if (!child || WaitForSingleObject(child.get(), 0) != WAIT_TIMEOUT)
        throw runtime_error("The Clash core is stopped.");
    return http(L"127.0.0.1", port, path, false, verb, secret, body, true, timeout);
}
JsonObject Core::get(wstring const& path) { return JsonObject::Parse(to_hstring(request(path))); }

std::string Core::compile(std::string_view source, Settings const& settings) const {
    return configuration(source, settings, port, to_string(secret));
}

void Core::reload(std::string_view yaml, std::stop_token cancellation) {
    pending_reload = true;
    if (tun_requested && tun_healthy() && same_tun(running_config, yaml)) {
        apply(setting_tun(yaml, true));
        if (!tun_enabled()) throw runtime_error("Clash lost its TUN listener.");
    } else {
        disable_tun();
        apply(yaml);
        if (tun_requested) enable_tun(cancellation);
    }
}

void Core::apply(std::string_view yaml) {
    auto current = get(L"/configs");
    auto release = listeners_to_release(yaml, static_cast<int>(current.GetNamedNumber(L"mixed-port", 0)),
                                        static_cast<int>(current.GetNamedNumber(L"socks-port", 0)));
    if (release.mixed || release.socks) {
        JsonObject patch;
        if (release.mixed) patch.SetNamedValue(L"mixed-port", JsonValue::CreateNumberValue(0));
        if (release.socks) patch.SetNamedValue(L"socks-port", JsonValue::CreateNumberValue(0));
        request(L"/configs", L"PATCH", json(patch));
    }
    JsonObject data;
    put(data, L"payload", to_hstring(yaml));
    request(L"/configs?force=true", L"PUT", json(data));
}

void Core::restore(int previous_mode, std::stop_token cancellation) {
    // A script may be nondeterministic. Replay the accepted bytes, including
    // any mode change that was patched separately after the last reload.
    disable_tun();
    apply(running_config);
    if (tun_requested) enable_tun(cancellation);
    mode(previous_mode);
    pending_reload = false;
}

void Core::mode(int index) {
    JsonObject data;
    put(data, L"mode", to_hstring(mode_keys.at(index)));
    request(L"/configs", L"PATCH", json(data));
}

void Core::select(wstring const& group, wstring const& target) {
    JsonObject data;
    put(data, L"name", target);
    request(L"/proxies/" + escape(group), L"PUT", json(data));
}

void Core::close(wstring const& id) {
    request(id.empty() ? L"/connections" : L"/connections/" + escape(id), L"DELETE");
}

bool Core::owns_listener(int number, wstring const& host) const {
    if (!child || number <= 0 || number > 65535) return false;
    auto pid = GetProcessId(child.get());
    // Mihomo may start successfully even when a different process owns the port.
    // A wildcard dual-stack listener appears in the IPv6 table on Windows.
    auto listeners = [](ULONG family) {
        std::vector<BYTE> buffer;
        DWORD bytes{};
        for (;;) {
            DWORD result = GetExtendedTcpTable(buffer.data(), &bytes, FALSE, family,
                                               TCP_TABLE_OWNER_PID_LISTENER, 0);
            if (result == NO_ERROR) return buffer;
            if (result != ERROR_INSUFFICIENT_BUFFER) winrt::throw_hresult(HRESULT_FROM_WIN32(result));
            buffer.resize(bytes);
        }
    };
    in_addr local{};
    bool v4 = InetPtonW(AF_INET, host.c_str(), &local) == 1;
    auto data = listeners(AF_INET);
    auto rows = reinterpret_cast<MIB_TCPTABLE_OWNER_PID const*>(data.data());
    for (DWORD i = 0; i < rows->dwNumEntries; ++i) {
        auto const& row = rows->table[i];
        if (v4 && ntohs(static_cast<u_short>(row.dwLocalPort)) == number &&
            (row.dwLocalAddr == local.s_addr || row.dwLocalAddr == INADDR_ANY))
            return row.dwOwningPid == pid;
    }
    data = listeners(AF_INET6);
    auto rows6 = reinterpret_cast<MIB_TCP6TABLE_OWNER_PID const*>(data.data());
    for (DWORD i = 0; i < rows6->dwNumEntries; ++i) {
        auto const& row = rows6->table[i];
        if (ntohs(static_cast<u_short>(row.dwLocalPort)) == number &&
            (std::ranges::all_of(row.ucLocalAddr, [](auto byte) { return byte == 0; }) ||
             (!v4 && std::memcmp(row.ucLocalAddr, &in6addr_loopback, 16) == 0)))
            return row.dwOwningPid == pid;
    }
    return false;
}

CoreStatus Core::status(ConfigOptions const& options) {
    CoreStatus result;
    auto config = get(L"/configs");
    result.version = string_field(get(L"/version"), L"version");
    auto mode = string_field(config, L"mode");
    result.mode = mode == L"global" ? 1 : mode == L"direct" ? 2 : 0;
    auto host = local_proxy_host(config.GetNamedBoolean(L"allow-lan", false) ? string_field(config, L"bind-address") : L"");
    result.proxy_error = host ? L"" : L"Set bind-address to a loopback address or wildcard for the system proxy.";
    result.host = std::move(host).value_or(L"127.0.0.1");
    auto listener = [&](PCWSTR key, std::optional<uint16_t> requested) {
        int number = static_cast<int>(config.GetNamedNumber(key, 0));
        if (requested && (number != *requested ||
            (number && result.proxy_error.empty() && !owns_listener(number, result.host))))
            throw runtime_error(std::format("Clash could not apply {} {}. Check for port conflicts.", to_string(key), *requested));
        return number;
    };
    result.ports = {listener(L"mixed-port", options.mixed), listener(L"port", options.http),
                     listener(L"socks-port", options.socks)};

    auto ranges = [&](PCWSTR key) -> std::optional<JsonArray> {
        auto value = config.GetNamedValue(key, nullptr);
        if (!value || value.ValueType() != JsonValueType::Array) return std::nullopt;
        return value.GetArray();
    };
    auto auth = config.GetNamedValue(L"authentication", nullptr);
    auto client = local_proxy_client(to_string(result.host));
    if (auth && auth.ValueType() == JsonValueType::Array && auth.GetArray().Size())
        result.proxy_error = L"The local proxy requires authentication. Configure the system proxy manually.";
    else if (!lan_allows(client, ranges(L"lan-allowed-ips"), ranges(L"lan-disallowed-ips"),
                         [](auto const& entry) { return to_string(entry.GetString()); }))
        result.proxy_error = std::format(L"The LAN ranges block the local proxy. Allow {}.", wstring_view(to_hstring(client)));
    return result;
}

static Target read_target(JsonObject const& object) {
    Target target;
    target.type = string_field(object, L"type");
    target.endpoint = is_endpoint(target.type, object.HasKey(L"all"));
    auto delay = [](JsonObject const& source) {
        auto value = source.GetNamedValue(L"history", nullptr);
        if (!value || value.ValueType() != JsonValueType::Array || !value.GetArray().Size()) return -1;
        auto history = value.GetArray();
        return static_cast<int>(history.GetObjectAt(history.Size() - 1).GetNamedNumber(L"delay", 0));
    };
    target.delay = delay(object);
    auto extra = object.GetNamedValue(L"extra", nullptr);
    if (extra && extra.ValueType() == JsonValueType::Object) {
        for (auto const& entry : extra.GetObject()) {
            auto sample = delay(entry.Value().GetObject());
            if (sample >= 0) target.history.emplace(entry.Key(), sample);
        }
    }
    return target;
}

ProxyCatalog Core::proxies() {
    ProxyCatalog catalog;
    auto& [groups, targets] = catalog;
    for (auto const& pair : get(L"/proxies").GetNamedObject(L"proxies")) {
        auto object = pair.Value().GetObject();
        targets.emplace(pair.Key(), read_target(object));
        auto all = object.GetNamedValue(L"all", nullptr);
        if (!all || all.ValueType() != JsonValueType::Array) continue;
        Group group;
        group.name = pair.Key();
        group.type = string_field(object, L"type");
        group.target = string_field(object, L"now");
        group.test_url = string_field(object, L"testUrl");
        if (group.test_url.empty()) group.test_url = default_test_url;
        group.expected = string_field(object, L"expectedStatus");
        for (auto const& value : all.GetArray()) group.targets.emplace_back(value.GetString());
        groups.push_back(std::move(group));
    }
    if (catalog.needs_providers()) {
        try {
            for (auto const& provider : get(L"/providers/proxies").GetNamedObject(L"providers")) {
                auto proxies = provider.Value().GetObject().GetNamedValue(L"proxies", nullptr);
                if (!proxies || proxies.ValueType() != JsonValueType::Array) continue;
                for (auto const& value : proxies.GetArray()) {
                    auto obj = value.GetObject();
                    auto name = string_field(obj, L"name");
                    if (targets.contains(name)) continue;
                    auto target = read_target(obj);
                    target.provider = provider.Key();
                    targets.emplace(name, std::move(target));
                }
            }
        } catch (winrt::hresult_error const&) {} catch (runtime_error const&) {}
    }
    std::ranges::sort(groups, [](auto const& a, auto const& b) {
        auto primary = [](Group const& group) {
            return group.manual() && !_wcsicmp(group.name.c_str(), L"Proxies");
        };
        if (primary(a) != primary(b)) return primary(a);
        return a.name < b.name;
    });
    return catalog;
}

LatencyRequest Core::check(wstring const& name, Target const& target, Group const& group) const {
    LatencyTest test{to_string(name), to_string(target.provider), to_string(group.test_url), to_string(group.expected)};
    auto path = L"/" + wstring(to_hstring(test.path()));
    return {name, group.test_url, [path = std::move(path), secret = secret, port = port] {
        auto response = http(L"127.0.0.1", port, path, false, L"GET", secret, {}, true, 10000);
        return static_cast<int>(JsonObject::Parse(to_hstring(response)).GetNamedNumber(L"delay"));
    }};
}

std::vector<Rule> Core::rules() {
    std::vector<Rule> result;
    for (auto const& item : get(L"/rules").GetNamedArray(L"rules")) {
        auto rule = item.GetObject();
        result.push_back({result.size() + 1, string_field(rule, L"type"),
                          string_field(rule, L"payload"), string_field(rule, L"proxy")});
    }
    return result;
}

Traffic Core::connections(bool details) {
    auto data = get(L"/connections");
    Traffic traffic;
    traffic.time = std::chrono::steady_clock::now();
    traffic.received = static_cast<uint64_t>(data.GetNamedNumber(L"downloadTotal", 0));
    traffic.sent = static_cast<uint64_t>(data.GetNamedNumber(L"uploadTotal", 0));
    auto entries = data.GetNamedValue(L"connections", nullptr);
    if (!entries || entries.ValueType() == JsonValueType::Null) return traffic;
    auto rows = entries.GetArray();
    traffic.count = rows.Size();
    if (!details) return traffic;
    traffic.rows.reserve(traffic.count);
    for (auto const& item : rows) {
        auto row = item.GetObject();
        auto meta = row.GetNamedObject(L"metadata");
        Connection c;
        c.id = string_field(row, L"id");
        if (c.id.empty()) continue;
        c.host = string_field(meta, L"host");
        if (c.host.empty()) c.host = string_field(meta, L"destinationIP");
        c.process = string_field(meta, L"process");
        if (c.process.empty()) c.process = fs::path(string_field(meta, L"processPath")).filename();
        c.network = string_field(meta, L"network");
        c.port = string_field(meta, L"destinationPort");
        if (c.host.empty()) c.host = L"Unknown destination";
        c.rule = string_field(row, L"rule");
        auto payload = string_field(row, L"rulePayload");
        if (!payload.empty()) c.rule += L" " + payload;
        c.received = static_cast<uint64_t>(row.GetNamedNumber(L"download", 0));
        c.sent = static_cast<uint64_t>(row.GetNamedNumber(L"upload", 0));
        if (auto value = row.GetNamedValue(L"chains", nullptr); value && value.ValueType() == JsonValueType::Array) {
            auto chains = value.GetArray();
            for (auto i = chains.Size(); i > 0; --i) {
                if (!c.route.empty()) c.route += L" › ";
                c.route += chains.GetAt(i - 1).GetString();
            }
        }
        traffic.rows.push_back(std::move(c));
    }
    return traffic;
}

}
