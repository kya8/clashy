#include "tun.hpp"
#include "tun_hash.hpp"
#include <cstring>
#include <utility>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace clashy {
namespace {
using Json = nlohmann::json;
constexpr auto service = "io.github.kya8.Clashy.Tun";
constexpr auto path = "/io/github/kya8/Clashy/Tun";
constexpr auto resource = "/io/github/kya8/Clashy/tun-install.sh";
constexpr auto helper = "/usr/local/libexec/clashy-tun";
using Bytes = std::unique_ptr<GBytes,decltype(&g_bytes_unref)>;

string network_settings(Json const& tun) {
    if (!tun.contains("file-descriptor") || !tun.contains("inet4-address") || !tun.contains("auto-route"))
        throw runtime_error("This core does not expose Linux TUN settings. Choose a compatible mihomo binary.");
    if (tun.value("auto-redirect",false))
        throw runtime_error("Linux TUN with an external descriptor does not support auto-redirect.");
    for (auto key : {"include-interface","exclude-interface","include-uid","exclude-uid",
                     "include-uid-range","exclude-uid-range","exclude-src-port","exclude-dst-port",
                     "exclude-src-port-range","exclude-dst-port-range","route-address-set","route-exclude-address-set"})
        if (tun.contains(key) && !tun.at(key).empty())
            throw runtime_error("The Linux TUN helper does not support " + string(key) + ".");
    auto ranges = [&](std::initializer_list<const char*> names) {
        std::vector<string> result;
        for (auto key : names) {
            if (!tun.contains(key)) continue;
            for (auto const& v : tun.at(key)) result.push_back(v.get<string>());
        }
        return result;
    };
    bool automatic = tun.at("auto-route");
    auto dns = tun.value("dns-mode","");
    auto mtu = tun.value("mtu",0);
    Json config{
        {"Addresses",ranges({"inet4-address","inet6-address"})},
        {"Routes",ranges({"route-address","inet4-route-address","inet6-route-address"})},
        {"Exclude",ranges({"route-exclude-address","inet4-route-exclude-address","inet6-route-exclude-address"})},
        {"AutoRoute",automatic},{"Strict",tun.value("strict-route",false)},{"GSO",tun.value("gso",false)},
        {"DNS",dns.empty() ? automatic : dns != "disabled"},{"MTU",mtu ? mtu : 9000}
    };
    return config.dump();
}
}

TunHelper tun_helper_status() {
    if (access(helper,X_OK) != 0) return {};
    auto file = std::format("/usr/share/dbus-1/system-services/{}.service",service);
    std::unique_ptr<GKeyFile,decltype(&g_key_file_unref)> info(g_key_file_new(),g_key_file_unref);
    if (!g_key_file_load_from_file(info.get(),file.c_str(),G_KEY_FILE_NONE,nullptr)) return {true,{}};
    return {true,wide(take(g_key_file_get_value(info.get(),"D-BUS Service","X-Clashy-Version",nullptr)))};
}

void manage_tun_helper(bool install) {
    Error error;
    Bytes script(g_resources_lookup_data(resource,G_RESOURCE_LOOKUP_FLAGS_NONE,error),g_bytes_unref);
    error.check();
    auto source = string(static_cast<const char*>(g_bytes_get_data(script.get(),nullptr)),g_bytes_get_size(script.get()));
    // A rejected authorization can close a stdin pipe before the helper is sent,
    // masking the installer's error with a broken pipe.
    Ref<GSubprocessLauncher> launcher(g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_PIPE));
    if (install) {
        auto file = fs::read_symlink("/proc/self/exe").parent_path() / "clashy-tun";
        g_subprocess_launcher_set_stdin_file_path(launcher.get(),file.c_str());
    }
    Ref<GSubprocess> task(g_subprocess_launcher_spawn(launcher.get(),error,"/usr/bin/pkexec","--disable-internal-agent",
        "/bin/sh","-c",source.c_str(),"clashy-tun",install ? "install" : "remove",
        CLASHY_TUN_HASH,CLASHY_REVISION,nullptr));
    error.check();
    GBytes* message{};
    g_subprocess_communicate(task.get(),nullptr,nullptr,nullptr,&message,error);
    Bytes output(message,g_bytes_unref);
    error.check();
    if (!g_subprocess_get_successful(task.get())) {
        if (g_subprocess_get_if_exited(task.get()) && g_subprocess_get_exit_status(task.get()) == 126)
            throw runtime_error("Administrator approval was cancelled.");
        if (output && g_bytes_get_size(output.get()))
            throw runtime_error(string(static_cast<const char*>(g_bytes_get_data(output.get(),nullptr)),g_bytes_get_size(output.get())));
        throw runtime_error("Check administrator authorization.");
    }
}

TunSession::~TunSession() {
    try { stop(); } catch (...) {}
}

int TunSession::prepare(Json const& tun) {
    auto settings = network_settings(tun);
    if (access(helper,X_OK) != 0)
        throw runtime_error("Install the TUN helper in Settings → TUN, then try again.");
    Error error;
    auto address = take(g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SYSTEM,nullptr,error));
    error.check();
    auto flags = GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                      G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION);
    // A private connection ties the lifetime of this tunnel to this client.
    bus.reset(g_dbus_connection_new_for_address_sync(address.c_str(),flags,nullptr,nullptr,error));
    error.check();
    GUnixFDList* raw{};
    auto result = g_dbus_connection_call_with_unix_fd_list_sync(bus.get(),service,path,service,"Prepare",
        g_variant_new("(us)",2u,settings.c_str()),G_VARIANT_TYPE("(h)"),G_DBUS_CALL_FLAGS_NONE,
        10000,nullptr,&raw,nullptr,error);
    Ref<GUnixFDList> descriptors(raw);
    if (g_error_matches(error.value,G_DBUS_ERROR,G_DBUS_ERROR_ACCESS_DENIED) ||
        g_error_matches(error.value,G_DBUS_ERROR,G_DBUS_ERROR_SERVICE_UNKNOWN))
        throw runtime_error("Install or update the TUN helper for this account in Settings → TUN.");
    error.check();
    gint index;
    g_variant_get(result,"(h)",&index);
    g_variant_unref(result);
    if (!descriptors || index != 0 || g_unix_fd_list_get_length(raw) != 1)
        throw runtime_error("Invalid TUN helper reply. Update the helper in Settings.");
    monitor = g_unix_fd_list_get(raw,index,error);
    error.check();
    // The system bus can carry this socket even when SELinux prevents the
    // bus daemon from handling /dev/net/tun itself.
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
    char byte{};
    iovec data{&byte,1};
    msghdr msg{};
    msg.msg_iov = &data;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    if (recvmsg(monitor,&msg,MSG_CMSG_CLOEXEC|MSG_DONTWAIT) != 1)
        throw runtime_error("Could not receive the tunnel from the helper.");
    auto header = CMSG_FIRSTHDR(&msg);
    if (!header || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
        header->cmsg_len != CMSG_LEN(sizeof(int)))
        throw runtime_error("The helper did not provide a TUN descriptor.");
    int device;
    std::memcpy(&device,CMSG_DATA(header),sizeof(device));
    return device;
}

void TunSession::call(const char* method) {
    Error error;
    auto reply = g_dbus_connection_call_sync(bus.get(),service,path,service,method,nullptr,
        G_VARIANT_TYPE_UNIT,G_DBUS_CALL_FLAGS_NONE,10000,nullptr,error);
    error.check();
    g_variant_unref(reply);
}

void TunSession::commit() {
    call("Commit");
    if (!healthy()) throw runtime_error("The TUN helper disconnected during startup.");
}

void TunSession::stop() {
    if (!bus) return;
    auto disconnect = [&] {
        if (monitor >= 0) ::close(std::exchange(monitor,-1));
        g_dbus_connection_close_sync(bus.get(),nullptr,nullptr);
        bus.reset();
    };
    try { if (monitor >= 0) call("Stop"); }
    catch (...) { disconnect(); throw; }
    disconnect();
}

bool TunSession::healthy() const {
    if (monitor < 0 || g_dbus_connection_is_closed(bus.get())) return false;
    pollfd fd{monitor,POLLIN,0};
    auto status = poll(&fd,1,0);
    return status == 0 || (status < 0 && errno == EINTR);
}
}
