#include "linux.hpp"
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
    return take(g_uri_escape_string(utf8(text).c_str(), nullptr, false));
}

wstring field(Json const& obj, char const* key) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null()) return {};
    return wide(it->is_string() ? it->get<string>() : it->dump());
}

class Core final : public CoreBackend {
    pid_t child{};
    uint16_t port{};
    string base, secret, accepted;
    std::mutex log_mutex;
    std::deque<wstring> history;
    std::jthread reader;

    string request(string const& path, const char* verb = "GET", Json const& body = nullptr) {
        if (!child || exited()) throw runtime_error("The Clash core is stopped.");
        return http(base + path, secret, verb, body.is_null() ? "" : body.dump());
    }
    Json get(string const& path) { return Json::parse(request(path)); }

    void read_logs(int fd, std::stop_token token) {
        string pending;
        char bytes[8192];
        pollfd pipe{fd, POLLIN, 0};
        while (!token.stop_requested()) {
            if (poll(&pipe, 1, 1000) <= 0) continue;
            auto n = read(fd, bytes, sizeof(bytes));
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
        }
        if (!pending.empty()) record(wide(pending));
    }

public:
    Fd pid_fd;
    ~Core() override { stop(); }

    void record(wstring line) override {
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

    void start(fs::path const&, fs::path const&, string const&, Settings const&, std::stop_token) override;
    void stop() noexcept override;
    bool owns_listener(int number, wstring const& host) const override;
    string compile(string const& source, Settings const& settings) const override {
        return configuration(source, settings, port, secret);
    }
    void reload(string const& yaml) override {
        // mihomo binds HTTP, then SOCKS, then mixed. Release any later
        // listener whose port is about to be reused by an earlier one.
        auto current = get("/configs");
        auto mixed = current.value("mixed-port",0);
        auto socks = current.value("socks-port",0);
        if (mixed || socks) {
            auto next = listener_ports(yaml);
            Json release = Json::object();
            if (mixed && (next.http == mixed || next.socks == mixed)) release["mixed-port"] = 0;
            if (socks && next.http == socks) release["socks-port"] = 0;
            if (!release.empty()) request("/configs","PATCH",release);
        }
        request("/configs?force=true","PUT",{{"payload",yaml}});
    }
    void accept(string yaml) override { accepted = std::move(yaml); }
    void restore(int previous) override { reload(accepted); mode(previous); }
    void mode(int index) override { request("/configs","PATCH",{{"mode",mode_keys.at(index)}}); }
    void select(wstring const& group, wstring const& target) override {
        request("/proxies/" + escape(group),"PUT",{{"name",utf8(target)}});
    }
    void close(wstring const& id) override {
        request(id.empty() ? "/connections" : "/connections/" + escape(id),"DELETE");
    }
    void status(State&, Options const&) override;
    bool groups(State&) override;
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

void Core::start(fs::path const& binary, fs::path const& dir, string const& source,
                 Settings const& settings, std::stop_token cancel) {
    if (!binary.is_absolute() || !is_executable(binary))
        throw runtime_error("Select an executable in Clash or choose Use Bundled.");
    fs::create_directories(dir);
    port = reserve_port();
    base = "http://127.0.0.1:" + std::to_string(port);
    secret = utf8(random_id());
    auto config = compile(source, settings);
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
    g_spawn_async_with_fds(dir.c_str(), const_cast<char**>(args), env, G_SPAWN_DO_NOT_REAP_CHILD,
        [](gpointer data) {
            if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != *static_cast<pid_t*>(data)) _exit(1);
        }, &parent, &child, input.value, writer.value, writer.value, error);
    g_strfreev(env);
    error.check();
    writer.reset();
    pid_fd.reset(checked(syscall(SYS_pidfd_open,child,0)));
    reader = std::jthread([this, fd=std::move(output)](std::stop_token token) {
        try { read_logs(fd.value,token); } catch (...) {}
    });
    auto deadline = std::chrono::steady_clock::now() + 45s;
    pollfd fd{pid_fd.value, POLLIN, 0};
    while (std::chrono::steady_clock::now() < deadline && !cancel.stop_requested()) {
        if (poll(&fd,1,80) > 0) throw runtime_error("Clash exited during startup. Check Logs for details.");
        if (!owns_listener(port,L"127.0.0.1")) continue;
        get("/version");
        accept(std::move(config));
        return;
    }
    throw runtime_error("The Clash controller did not become ready.");
}

void Core::stop() noexcept {
    if (!child) return;
    kill(child, SIGTERM);
    pollfd fd{pid_fd.value,POLLIN,0};
    if (pid_fd.value < 0 || poll(&fd,1,3000) <= 0) kill(child,SIGKILL);
    while (waitpid(child,nullptr,0)<0 && errno==EINTR) {}
    child = 0;
    pid_fd.reset();
    reader = {};
    secret.clear();
    accepted.clear();
    port = 0;
}

void Core::status(State& state, Options const& options) {
    auto json = get("/configs");
    state.version = field(get("/version"),"version");
    auto mode = json.value("mode","rule");
    state.mode = mode == "direct" ? 2 : mode == "global" ? 1 : 0;
    state.proxy_error.clear();
    state.host = L"127.0.0.1";
    if (json.value("allow-lan",false)) {
        auto host = field(json,"bind-address");
        if (host == L"::1" || host == L"[::1]") state.host = L"::1";
        else if (host.starts_with(L"127.") && Prefix("127.0.0.0/8").contains(utf8(host))) state.host = host;
        else if (!host.empty() && host != L"*" && host != L"0.0.0.0" && host != L"::" && host != L"[::]")
            state.proxy_error = L"Use a loopback address or wildcard for the local proxy.";
    }
    auto listener = [&](char const* name, string const& setting) {
        int port = json.value(name,0);
        if (!setting.empty() && (std::stoi(setting) != port ||
            (port && state.proxy_error.empty() && !owns_listener(port,state.host))))
            throw runtime_error("Clash could not apply " + string(name) + " " + setting + ".");
        return port;
    };
    int mixed = listener("mixed-port",options.mixed);
    state.port = listener("port",options.http);
    state.socks = listener("socks-port",options.socks);
    if (!state.port) state.port = mixed;
    if (!state.socks) state.socks = mixed;
    auto contains = [&](char const* key, bool fallback) {
        if (!json[key].is_array()) return fallback;
        for (auto const& range : json[key])
            if (Prefix(range.get<string>()).contains(utf8(state.host))) return true;
        return false;
    };
    if (!state.socks && !state.port) state.proxy_error = L"Enable a local proxy listener first.";
    else if (!json["authentication"].empty()) state.proxy_error = L"The proxy requires authentication.";
    else if (!contains("lan-allowed-ips",true) || contains("lan-disallowed-ips",false))
        state.proxy_error = L"The LAN access rules block the local proxy.";
}

Target read_target(Json const& obj) {
    Target result;
    result.type = field(obj,"type");
    constexpr std::array builtin{L"Direct"sv,L"Reject"sv,L"RejectDrop"sv,L"Compatible"sv,
                                 L"Pass"sv,L"PassRule"sv,L"Rematch"sv,L"Dns"sv};
    result.endpoint = !obj.contains("all") && std::ranges::find(builtin,result.type)==builtin.end();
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

bool Core::groups(State& state) {
    std::vector<Group> groups;
    std::map<wstring,Target> targets;
    auto data = get("/proxies");
    for (auto const& [key,item] : data.at("proxies").items()) {
        auto name = wide(key);
        targets[name] = read_target(item);
        if (!item.contains("all")) continue;
        Group group{name,field(item,"type"),field(item,"now"),{},field(item,"testUrl"),field(item,"expectedStatus")};
        if (group.test_url.empty()) group.test_url = L"https://www.gstatic.com/generate_204";
        for (auto const& item_name : item.at("all")) group.targets.push_back(wide(item_name.get<string>()));
        groups.push_back(std::move(group));
    }
    if (std::ranges::any_of(groups,[&](Group const& group){
        return std::ranges::any_of(group.targets,[&](auto const& name){ return !targets.contains(name); });
    })) {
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
    if (state.groups == groups && state.targets == targets) return false;
    state.groups = std::move(groups);
    state.targets = std::move(targets);
    return true;
}

LatencyRequest Core::check(wstring const& name, Target const& target, Group const& group) const {
    auto path = target.provider.empty() ? "/proxies/" + escape(name) + "/delay" :
        "/providers/proxies/" + escape(target.provider) + "/" + escape(name) + "/healthcheck";
    path += "?timeout=5000&url=" + escape(group.test_url);
    if (!group.expected.empty()) path += "&expected=" + escape(group.expected);
    return {name,wide(path),wide(secret),group.test_url,port};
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
    void reset() override {
        eventfd_t value{};
        while (eventfd_read(wake.value,&value) < 0 && errno == EINTR) {}
    }
    void pause() override {
        pollfd fd{wake.value,POLLIN,0};
        while (poll(&fd,1,-1) < 0 && errno == EINTR) {}
        reset();
    }
    bool exited() override { return core.exited(); }
    std::optional<Launch> wait(std::chrono::milliseconds delay) override {
        pollfd fds[]{{wake.value,POLLIN,0},{core.pid_fd.value,POLLIN,0}};
        if (poll(fds,2,static_cast<int>(delay.count())) < 0 && errno!=EINTR) checked(-1);
        if (fds[0].revents) reset();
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

int LatencyRequest::run() const {
    auto response = http("http://127.0.0.1:" + std::to_string(port) + utf8(path),utf8(secret));
    return Json::parse(response).at("delay").get<int>();
}
}
