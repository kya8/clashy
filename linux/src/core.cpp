#include "tun.hpp"
#include <clashy/configuration.hpp>
#include <clashy/network.hpp>
#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <ctime>
#include <deque>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

namespace clashy {
using namespace std::chrono_literals;
using Json = nlohmann::json;
namespace {
int checked(int result) {
    if (result == -1) throw std::system_error(errno, std::generic_category());
    return result;
}
struct Fd {
    int value;
    explicit Fd(int fd = -1) : value(fd) {}
    Fd(Fd&& f) noexcept : value(std::exchange(f.value, -1)) {}
    ~Fd() { reset(); }
    void reset(int fd = -1) {
        if (value >= 0) ::close(value);
        value = fd;
    }
};

size_t append_response(char* bytes, size_t size, size_t count, void* context) noexcept {
    auto& out = *static_cast<string*>(context);
    auto n = size * count;
    if (n > (32 << 20) - out.size()) return 0;
    try { out.append(bytes, n); } catch (...) { return 0; }
    return n;
}

string http(string const& url, string const& secret = {}, const char* method = "GET",
            string const& data = {}, bool direct = true, long timeout = 12) {
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> client(curl_easy_init(), curl_easy_cleanup);
    auto handle = client.get();
    if (!handle) throw runtime_error("Could not initialize HTTP.");
    string out;
    auto headers = curl_slist_append(nullptr, "Accept: */*");
    if (!secret.empty()) {
        headers = curl_slist_append(headers, ("Authorization: Bearer " + secret).c_str());
        headers = curl_slist_append(headers, "Content-Type: application/json");
    }
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> cleanup(headers, curl_slist_free_all);
    curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
    if (auto ca = g_getenv("SSL_CERT_FILE")) curl_easy_setopt(handle, CURLOPT_CAINFO, ca);
    curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(handle, CURLOPT_USERAGENT, "clash.meta/Clashy");
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, timeout);
    curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(handle, CURLOPT_FOLLOWLOCATION, secret.empty() ? 1L : 0L);
    curl_easy_setopt(handle, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(handle, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    if (direct) curl_easy_setopt(handle, CURLOPT_PROXY, "");
    else {
        // libcurl understands proxy environment variables, but does not
        // consult GNOME or Plasma for their manual desktop proxy settings.
        bool https = url.starts_with("https://");
        if (!g_getenv(https ? "https_proxy" : "http_proxy") && !(https && g_getenv("HTTPS_PROXY")) &&
            !g_getenv("ALL_PROXY") && !g_getenv("all_proxy")) {
            auto route = subscription_proxy(https);
            if (!route.address.empty()) {
                curl_easy_setopt(handle, CURLOPT_PROXY,route.address.c_str());
                curl_easy_setopt(handle, CURLOPT_NOPROXY,route.bypass.c_str());
            }
        }
    }
    if (!data.empty()) curl_easy_setopt(handle, CURLOPT_POSTFIELDS, data.c_str());
    curl_easy_setopt(handle, CURLOPT_CUSTOMREQUEST, method);
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, append_response);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &out);
    auto result = curl_easy_perform(handle);
    if (result != CURLE_OK) throw runtime_error(curl_easy_strerror(result));
    long status{};
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
    if (status < 200 || status >= 300) {
        auto error = Json::parse(out, nullptr, false);
        auto message = error.is_object() ? error.value("message","") : "";
        throw runtime_error("HTTP " + std::to_string(status) + (message.empty() ? "" : " " + message));
    }
    return out;
}

uint16_t reserve_port() {
    Fd fd(checked(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    auto ptr = reinterpret_cast<sockaddr*>(&address);
    socklen_t length = sizeof(address);
    checked(bind(fd.value, ptr, length));
    checked(getsockname(fd.value, ptr, &length));
    return ntohs(address.sin_port);
}

string escape(wstring const& text) {
    return url_component(utf8(text));
}

wstring field(Json const& obj, char const* key) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return {};
    return wide(it->is_string() ? it->get<string>() : it->dump());
}

class Core final : public CoreBackend {
    pid_t child{};
    uint16_t port{};
    string base, secret, accepted, dns_mode;
    fs::path binary, dir;
    TunSession tunnel;
    static constexpr int tun_fd = 3;
    bool supports_tun_gso{}, tun_gso{};
    bool active_tun{}, replacing_tun{}, pending_reload{};
    std::stop_token cancellation;
    std::mutex log_mutex;
    std::deque<wstring> history;
    std::jthread reader;

    string request(string const& path, const char* verb = "GET", Json const& body = nullptr) {
        if (!child || exited()) throw runtime_error("The Clash core is stopped.");
        return http(base + path, secret, verb, body.is_null() ? "" : body.dump());
    }
    Json get(string const& path) { return Json::parse(request(path)); }
    void launch(string const& config, int descriptor = -1);
    void terminate() noexcept;
    void stop_tunnel() noexcept;
    void attach(string_view yaml);
    void verify_tun();
    void replace_tun(string_view yaml);

    void read_logs(int fd) {
        string pending;
        char bytes[8192];
        pollfd fds[]{{pid_fd.value, POLLIN, 0}, {fd, POLLIN, 0}};
        for (;;) {
            if (poll(fds, std::size(fds), -1) < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (!(fds[1].revents & POLLIN)) break;
            auto n = read(fd, bytes, sizeof(bytes));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            pending.append(bytes, n);
            size_t begin{};
            for (;;) {
                auto end = pending.find('\n', begin);
                if (end == string::npos) break;
                if (end > begin) record(wide(string_view(pending).substr(begin, end - begin)));
                begin = end + 1;
            }
            pending.erase(0, begin);
            if (pending.size() > 65536) pending.clear();
            // Drain a closed pipe, but don't follow inherited writers after core exit.
            if (fds[0].revents && !(fds[1].revents & POLLHUP)) break;
        }
        if (!pending.empty()) record(wide(pending));
    }

public:
    Fd pid_fd;
    ~Core() override { stop(); }

    void record(wstring line) override {
        auto now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now,&local);
        line.insert(0,std::format(L"{:02}:{:02}:{:02}  ",local.tm_hour,local.tm_min,local.tm_sec));
        std::lock_guard lock(log_mutex);
        if (history.size() >= 2000) history.pop_front();
        history.push_back(std::move(line));
    }
    std::vector<wstring> logs() override {
        std::lock_guard lock(log_mutex);
        return {history.begin(), history.end()};
    }
    void clear_logs() override {
        std::lock_guard lock(log_mutex);
        history.clear();
    }
    bool exited() const {
        siginfo_t info{};
        return child && waitid(P_PID, child, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid == child;
    }

    void start(fs::path const&, fs::path const&, string_view, Settings const&, std::stop_token) override;
    void stop() noexcept override;
    void set_tun(bool enabled, std::stop_token token) override;
    bool tun_healthy() const override { return active_tun && tunnel.healthy(); }
    int tun_signal() const { return tunnel.signal_fd(); }
    bool owns_listener(int number, wstring const& host) const override;
    string compile(string_view source, Settings const& settings) const override {
        return configuration(source, settings, port, secret);
    }
    void reload(string_view yaml, std::stop_token token) override {
        cancellation = token;
        pending_reload = true;
        if (active_tun && (replacing_tun || !same_tun(accepted,yaml))) return replace_tun(yaml);
        auto current = get("/configs");
        auto release = listeners_to_release(yaml, current.value("mixed-port",0), current.value("socks-port",0));
        Json patch = Json::object();
        if (release.mixed) patch["mixed-port"] = 0;
        if (release.socks) patch["socks-port"] = 0;
        if (!patch.empty()) request("/configs","PATCH",patch);
        if (active_tun) {
            request("/configs?force=true","PUT",{{"payload",setting_tun(yaml,true,tun_fd,true)}});
            verify_tun();
        } else request("/configs?force=true","PUT",{{"payload",yaml}});
    }
    void accept(string yaml) override {
        accepted = std::move(yaml);
        replacing_tun = pending_reload = false;
    }
    void restore(int previous, std::stop_token token) override {
        cancellation = token;
        reload(accepted,token);
        mode(previous);
        replacing_tun = pending_reload = false;
    }
    void mode(int index) override { request("/configs","PATCH",{{"mode",mode_keys.at(index)}}); }
    void select(wstring const& group, wstring const& target) override {
        request("/proxies/" + escape(group),"PUT",{{"name",utf8(target)}});
    }
    void close(wstring const& id) override {
        request(id.empty() ? "/connections" : "/connections/" + escape(id),"DELETE");
    }
    CoreStatus status(ConfigOptions const&) override;
    ProxyCatalog proxies() override;
    LatencyRequest check(wstring const&, Target const&, Group const&) const override;
    Traffic connections(bool details) override;
    std::vector<Rule> rules() override;
};

// Match listening sockets against the child's descriptors before sending
// credentials or pointing desktop applications at a local port.
bool Core::owns_listener(int number, wstring const& host) const {
    if (!child) return false;
    auto root = fs::path("/proc") / std::to_string(child);
    std::set<string> sockets;
    std::error_code ec;
    for (auto const& entry : fs::directory_iterator(root / "fd")) {
        auto link = fs::read_symlink(entry, ec).string();
        if (link.starts_with("socket:[")) sockets.insert(link);
    }
    for (auto name : {"tcp", "tcp6"}) {
        std::ifstream list(root / "net" / name);
        string line;
        while (std::getline(list,line)) {
            std::istringstream input(line);
            string ignore, local, state, inode;
            if (!(input >> ignore >> local >> ignore >> state >> ignore >> ignore >> ignore
                        >> ignore >> ignore >> inode) || state != "0A") continue;
            auto colon = local.find(':');
            if (colon == local.npos || std::stoi(local.substr(colon+1),nullptr,16) != number ||
                !sockets.contains("socket:[" + inode + "]")) continue;
            uint32_t words[4]{};
            for (size_t i=0; i<colon/8 && i<4; ++i)
                words[i] = std::stoul(local.substr(i*8,8),nullptr,16);
            char addr[INET6_ADDRSTRLEN]{};
            if (!inet_ntop(colon == 8 ? AF_INET : AF_INET6,words,addr,sizeof(addr))) continue;
            string ip(addr);
            if (ip == utf8(host) || ip == "::" || ip == "::ffff:" + utf8(host) ||
                (ip == "0.0.0.0" && host != L"::1")) return true;
        }
    }
    return false;
}

void Core::start(fs::path const& binary, fs::path const& dir, string_view source,
                 Settings const& settings, std::stop_token cancel) {
    if (!binary.is_absolute() || !is_executable(binary))
        throw runtime_error("Select an executable in Clash or choose Use Bundled.");
    fs::create_directories(dir);
    port = reserve_port();
    base = "http://127.0.0.1:" + std::to_string(port);
    secret = utf8(random_id());
    auto config = compile(source, settings);
    this->binary = binary;
    this->dir = dir;
    cancellation = cancel;
    launch(config);
    accept(std::move(config));
}

void Core::launch(string const& config, int descriptor) {
    Fd input(checked(memfd_create("clashy", MFD_CLOEXEC)));
    if (write(input.value, config.data(), config.size()) != static_cast<ssize_t>(config.size()))
        throw runtime_error("Could not prepare the core configuration.");
    checked(lseek(input.value,0,SEEK_SET));
    int pipes[2];
    checked(pipe2(pipes,O_CLOEXEC));
    Fd output(pipes[0]), writer(pipes[1]);
    const char* args[]{binary.c_str(),"-d",".","-f","-",nullptr};
    auto env = g_get_environ();
    for (auto key : {"CLASH_HOME_DIR","CLASH_CONFIG_FILE","CLASH_EXTERNAL_CONTROLLER","CLASH_SECRET",
                     "CLASH_EXTERNAL_UI","SAFE_PATHS","GIO_EXTRA_MODULES",
                     "GDK_PIXBUF_MODULE_FILE","LD_LIBRARY_PATH","GDK_DISABLE","GSK_RENDERER"})
        env = g_environ_unsetenv(env,key);
    auto parent = getpid();
    Error error;
    g_spawn_async_with_pipes_and_fds(dir.c_str(), args, env, G_SPAWN_DO_NOT_REAP_CHILD,
        [](gpointer data) {
            if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != *static_cast<pid_t*>(data)) _exit(1);
        }, &parent, input.value, writer.value, writer.value, &descriptor, &tun_fd, descriptor >= 0 ? 1 : 0,
        &child, nullptr, nullptr, nullptr, error);
    g_strfreev(env);
    error.check();
    writer.reset();
    pid_fd.reset(checked(syscall(SYS_pidfd_open,child,0)));
    reader = std::jthread([this, fd=std::move(output)] {
        try { read_logs(fd.value); } catch (...) {}
    });
    auto deadline = std::chrono::steady_clock::now() + 45s;
    pollfd fd{pid_fd.value, POLLIN, 0};
    while (std::chrono::steady_clock::now() < deadline && !cancellation.stop_requested()) {
        if (poll(&fd,1,80) > 0) throw runtime_error("Clash exited during startup. Check Logs for details.");
        if (!owns_listener(port,L"127.0.0.1")) continue;
        supports_tun_gso = get("/version").value("clashy-tun-gso",false);
        return;
    }
    throw runtime_error("The Clash controller did not become ready.");
}

void Core::terminate() noexcept {
    if (!child) return;
    kill(child, SIGTERM);
    pollfd fd{pid_fd.value,POLLIN,0};
    if (pid_fd.value < 0 || poll(&fd,1,3000) <= 0) kill(child,SIGKILL);
    while (waitpid(child,nullptr,0)<0 && errno==EINTR) {}
    child = 0;
    reader = {};
    pid_fd.reset();
}

void Core::stop_tunnel() noexcept {
    try { tunnel.stop(); }
    catch (...) {
        auto message = L"Could not finish TUN cleanup. Retry TUN to repair network rules. " + error_text();
        record(message);
        post([text=utf8(message)] { notify("Clashy",text); });
    }
}

void Core::stop() noexcept {
    terminate();
    stop_tunnel();
    active_tun = replacing_tun = pending_reload = false;
    binary.clear();
    dir.clear();
    secret.clear();
    accepted.clear();
    port = 0;
}

void Core::verify_tun() {
    auto deadline = std::chrono::steady_clock::now() + 5s;
    do {
        if (!tunnel.healthy()) throw runtime_error("The TUN session was lost.");
        auto tun = get("/configs").at("tun");
        if (tun.value("enable",false) && tun.value("file-descriptor",0) == tun_fd) {
            if (tun.value("gso",false) != tun_gso || (tun_gso && !supports_tun_gso))
                throw runtime_error("The restarted core did not accept the requested TUN packet format.");
            // A core may report the requested options even if startup failed.
            // Check that the process still holds our attached TUN descriptor.
            auto info = fs::path("/proc") / std::to_string(child) / "fdinfo" / std::to_string(tun_fd);
            std::ifstream fields(info);
            string line;
            while (std::getline(fields,line)) if (line.starts_with("iff:\tclashy")) return;
            break;
        }
        std::this_thread::sleep_for(80ms);
    } while (!cancellation.stop_requested() && std::chrono::steady_clock::now() < deadline);
    throw runtime_error("The core did not attach the tunnel. Check its TUN support and logs.");
}

void Core::attach(string_view yaml) {
    auto current = get("/configs");
    if (!current.contains("tun")) throw runtime_error("The selected core does not expose TUN support.");
    auto const& tun = current.at("tun");
    // Virtio headers change the packet format. Only request them when both
    // the profile and the core explicitly support GSO on inherited devices.
    tun_gso = tun.value("gso",false);
    if (tun_gso && !supports_tun_gso)
        throw runtime_error("TUN GSO requires a compatible core. Choose the bundled core or disable tun.gso.");
    dns_mode = tun.value("dns-mode","");
    Fd descriptor(tunnel.prepare(tun));
    auto config = setting_tun(yaml,true,tun_fd,true);
    terminate();
    launch(config,descriptor.value);
    verify_tun();
    tunnel.commit();
}

void Core::replace_tun(string_view yaml) {
    // Ask mihomo to resolve its own effective addresses and defaults with
    // TUN off. A fresh descriptor can only be inherited at process launch.
    replacing_tun = true;
    terminate();
    tunnel.stop();
    launch(string(yaml));
    attach(yaml);
}

void Core::set_tun(bool enabled, std::stop_token token) {
    cancellation = token;
    if (enabled) {
        active_tun = true;
        attach(accepted);
        return;
    }

    // A failed rollback can leave an otherwise responsive controller serving
    // an unaccepted profile. Disabling the listener alone cannot restore it.
    bool restart = !child || exited() || pending_reload;
    if (!restart && active_tun && tunnel.signal_fd() >= 0) {
        try {
            request("/configs","PATCH",{{"tun",{{"enable",false},{"file-descriptor",0},{"dns-mode",dns_mode}}}});
            auto tun = get("/configs").at("tun");
            restart = tun.at("enable").get<bool>() || tun.value("dns-mode","") != dns_mode;
        } catch (...) { restart = true; }
    }
    active_tun = replacing_tun = pending_reload = false;
    if (restart) terminate();
    stop_tunnel();
    if (restart) launch(accepted);
}

CoreStatus Core::status(ConfigOptions const& options) {
    CoreStatus result;
    auto json = get("/configs");
    result.version = field(get("/version"),"version");
    auto mode = json.value("mode","rule");
    result.mode = mode == "direct" ? 2 : mode == "global" ? 1 : 0;
    auto host = local_proxy_host(json.value("allow-lan", false) ? field(json, "bind-address") : L"");
    if (host && host->starts_with(L"127.") && !Prefix("127.0.0.0/8").contains(utf8(*host))) host.reset();
    result.proxy_error = host ? L"" : L"Use a loopback address or wildcard for the local proxy.";
    result.host = std::move(host).value_or(L"127.0.0.1");
    auto listener = [&](char const* name, std::optional<uint16_t> setting) {
        int port = json.value(name,0);
        if (setting && (*setting != port ||
            (port && result.proxy_error.empty() && !owns_listener(port,result.host))))
            throw runtime_error("Clash could not apply " + string(name) + " " + port_text(setting) + ".");
        return port;
    };
    result.ports = {listener("mixed-port", options.mixed), listener("port", options.http),
                     listener("socks-port", options.socks)};
    auto ranges = [&](char const* key) { return json[key].get_ptr<Json::array_t const*>(); };
    if (!result.ports.enabled()) result.proxy_error = L"Enable a local proxy listener first.";
    else if (!json["authentication"].empty()) result.proxy_error = L"The proxy requires authentication.";
    else if (!lan_allows(local_proxy_client(utf8(result.host)), ranges("lan-allowed-ips"), ranges("lan-disallowed-ips"),
                         [](Json const& entry) -> string_view { return entry.get_ref<string const&>(); }))
        result.proxy_error = L"The LAN access rules block the local proxy.";
    return result;
}

Target read_target(Json const& obj) {
    Target result;
    result.type = field(obj,"type");
    result.endpoint = is_endpoint(result.type, obj.contains("all"));
    auto delay = [](Json const& source) {
        if (!source.contains("history") || source.at("history").empty()) return -1;
        return source.at("history").back().value("delay",0);
    };
    result.delay = delay(obj);
    if (obj.contains("extra")) {
        for (auto const& [url,entry] : obj.at("extra").items())
            if (auto ms=delay(entry); ms>=0) result.history[wide(url)] = ms;
    }
    return result;
}

ProxyCatalog Core::proxies() {
    ProxyCatalog catalog;
    auto& [groups, targets] = catalog;
    auto data = get("/proxies");
    for (auto const& [key,item] : data.at("proxies").items()) {
        auto name = wide(key);
        targets[name] = read_target(item);
        if (!item.contains("all")) continue;
        Group group{name,field(item,"type"),field(item,"now"),{},field(item,"testUrl"),field(item,"expectedStatus")};
        if (group.test_url.empty()) group.test_url = default_test_url;
        for (auto const& item_name : item.at("all")) group.targets.push_back(wide(item_name.get<string>()));
        groups.push_back(std::move(group));
    }
    if (catalog.needs_providers()) {
        try {
            auto providers = get("/providers/proxies");
            for (auto& [key,provider] : providers["providers"].items()) {
                for (auto const& target : provider["proxies"]) {
                    auto name = field(target,"name");
                    if (targets.contains(name)) continue;
                    targets[name] = read_target(target);
                    targets[name].provider = wide(key);
                }
            }
        } catch (std::exception const& e) { record(wide(e.what())); }
    }
    std::ranges::sort(groups,[](Group const& a, Group const& b) {
        auto first = [](Group const& g) { return g.manual() && wcscasecmp(g.name.c_str(),L"Proxies")==0; };
        return first(a) != first(b) ? first(a) : a.name < b.name;
    });
    return catalog;
}

LatencyRequest Core::check(wstring const& name, Target const& target, Group const& group) const {
    LatencyTest test{utf8(name),utf8(target.provider),utf8(group.test_url),utf8(group.expected)};
    auto path = "/" + test.path();
    return {name,group.test_url,[path=std::move(path),secret=secret,port=port] {
        auto response = http("http://127.0.0.1:" + std::to_string(port) + path,secret);
        return Json::parse(response).at("delay").get<int>();
    }};
}

Traffic Core::connections(bool details) {
    auto data = get("/connections");
    Traffic result;
    result.time = std::chrono::steady_clock::now();
    result.received = data.value("downloadTotal",uint64_t{});
    result.sent = data.value("uploadTotal",uint64_t{});
    result.count = data["connections"].size();
    if (!details) return result;
    result.rows.reserve(result.count);
    for (auto const& row : data["connections"]) {
        auto const& meta = row.at("metadata");
        auto& c = result.rows.emplace_back();
        c.id = field(row,"id");
        c.host = field(meta,"host");
        if (c.host.empty()) c.host = field(meta,"destinationIP");
        if (c.host.empty()) c.host = L"Unknown destination";
        c.port = field(meta,"destinationPort");
        c.network = field(meta,"network");
        c.process = field(meta,"process");
        if (c.process.empty()) c.process = wide(native_path(field(meta,"processPath")).filename().string());
        c.rule = field(row,"rule");
        if (auto payload=field(row,"rulePayload"); !payload.empty()) c.rule += L" " + payload;
        c.received = row.value("download",uint64_t{});
        c.sent = row.value("upload",uint64_t{});
        if (row.contains("chains")) {
            auto& chain = row.at("chains");
            for (auto it=chain.rbegin(); it!=chain.rend(); ++it) {
                if (!c.route.empty()) c.route += L" › ";
                c.route += wide(it->get<string>());
            }
        }
    }
    return result;
}

std::vector<Rule> Core::rules() {
    auto data = get("/rules");
    std::vector<Rule> rows;
    rows.reserve(data["rules"].size());
    for (auto const& r : data["rules"])
        rows.push_back({rows.size()+1,field(r,"type"),field(r,"payload"),field(r,"proxy")});
    return rows;
}

class Events final : public EventLoop {
    Core& core;
    Fd wake{checked(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK))};
public:
    explicit Events(Core& core) : core(core) {}
    bool primary(Launch) override { return true; } // GApplication already owns the bus name.
    void notify() override {
        while (eventfd_write(wake.value,1) < 0 && errno == EINTR) {}
    }
    bool exited() override { return core.exited(); }
    std::optional<Launch> wait(std::chrono::milliseconds delay) override {
        pollfd fds[]{{wake.value,POLLIN,0},{core.pid_fd.value,POLLIN,0},{core.tun_signal(),POLLIN,0}};
        if (poll(fds,std::size(fds),static_cast<int>(delay.count())) < 0 && errno!=EINTR) checked(-1);
        if (fds[0].revents) {
            eventfd_t value{};
            while (eventfd_read(wake.value,&value) < 0 && errno == EINTR) {}
        }
        return {};
    }
};
}

Services make_services() {
    auto core = std::make_unique<Core>();
    auto events = std::make_unique<Events>(*core);
    return {std::move(core),std::move(events)};
}

string fetch(wstring const& source, bool directly) {
    if (source.starts_with(L"https://") || source.starts_with(L"http://"))
        return http(utf8(source),{},"GET",{},directly,30);
    if (!native_path(source).is_absolute()) throw runtime_error("Choose a local file or enter an HTTP or HTTPS URL.");
    return read_file(native_path(source));
}

}
