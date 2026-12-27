#include "app.hpp"
#include <curl/curl.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace clashy {
namespace {
using Launch = Client::Launch;
constexpr auto usage = "Usage: clashy [--minimized | --mode rule|global|direct | --system-proxy on|off]";
Launch parse(int argc, char** argv) {
    if (argc == 1) return Launch::open;
    if (argc == 2 && argv[1] == "--minimized"sv) return Launch::minimized;
    if (argc == 3 && argv[1] == "--mode"sv) {
        for (int i = 0; i < 3; ++i)
            if (argv[2] == mode_keys[i]) return static_cast<Launch>(int(Launch::rule)+i);
    }
    if (argc == 3 && argv[1] == "--system-proxy"sv) {
        if (argv[2] == "on"sv) return Launch::proxy_on;
        if (argv[2] == "off"sv) return Launch::proxy_off;
    }
    throw runtime_error(usage);
}

// Fork before GLib creates threads. A cold command reports its result over
// this pipe and keeps the session bus name. A warm command is forwarded by
// GApplication, which propagates the primary's error output and exit code.
int result_fd = -1;
int background() {
    int fds[2];
    if (pipe2(fds,O_CLOEXEC)) throw runtime_error(g_strerror(errno));
    auto pid = fork();
    if (pid < 0) throw runtime_error(g_strerror(errno));
    if (pid > 0) {
        close(fds[1]);
        unsigned char status{};
        ssize_t n;
        do { n = read(fds[0],&status,1); } while (n < 0 && errno == EINTR);
        close(fds[0]);
        if (n != 1 || !(status & 0x80)) {
            while (waitpid(pid,nullptr,0) < 0 && errno == EINTR) {}
        }
        return n == 1 ? status & 0x7f : 1;
    }
    close(fds[0]);
    setsid();
    result_fd = fds[1];
    return -1;
}

void finish(unsigned char status, bool staying = false) {
    if (result_fd < 0) return;
    if (staying) status |= 0x80;
    fflush(stderr);
    int fd = open("/dev/null",O_RDWR);
    if (fd >= 0) {
        for (int i = 0; i < 3; ++i) dup2(fd,i);
        if (fd > 2) close(fd);
    }
    while (write(result_fd,&status,1) < 0 && errno == EINTR) {}
    close(std::exchange(result_fd,-1));
}

int command(App& app, GApplicationCommandLine* line) {
    int argc{};
    std::unique_ptr<char*, decltype(&g_strfreev)> args(
        g_application_command_line_get_arguments(line,&argc),g_strfreev);
    try {
        auto action = parse(argc,args.get());
        if (app.quitting) throw runtime_error("Clashy is shutting down.");
        if (!app.client) {
            if (!g_application_get_dbus_connection(G_APPLICATION(app.application)))
                throw runtime_error("Clashy needs a desktop session bus.");
            app.client = std::make_unique<Client>([&app](Update u) { app.publish(std::move(u)); },action);
            g_application_hold(G_APPLICATION(app.application));
            app.open_on_load = action == Launch::open;
        } else if (action == Launch::open) app.open();
        if (action == Launch::open) return 0;
        if (action == Launch::minimized) {
            if (!g_application_command_line_get_is_remote(line)) finish(0,true);
        } else {
            auto job = action <= Launch::direct ? Client::set_mode(int(action)-int(Launch::rule))
                                                : Client::set_proxy(action == Launch::proxy_on);
            auto request = std::shared_ptr<GApplicationCommandLine>(retain(line));
            app.client->submit(std::move(job),[request](wstring error) {
                post([request,error=std::move(error)] {
                    auto line = request.get();
                    if (!error.empty()) g_application_command_line_printerr(line,"%s\n",utf8(error).c_str());
                    g_application_command_line_set_exit_status(line,!error.empty());
                    if (!g_application_command_line_get_is_remote(line)) finish(!error.empty(),true);
                });
            });
        }
        return 0;
    } catch (std::exception const& error) {
        g_application_command_line_printerr(line,"%s\n",error.what());
        return 1;
    }
}
}
}

int main(int argc, char** argv) {
    using namespace clashy;
    umask(0077);
    try {
        if (argc == 2) {
            if (argv[1] == "--help"sv) { puts(usage); return 0; }
            if (argv[1] == "--integrate"sv || argv[1] == "--unintegrate"sv) {
                integrate(argv[1] == "--integrate"sv);
                return 0;
            }
        }
        if (parse(argc,argv) != Launch::open) {
            if (auto status = background(); status >= 0) return status;
        }
        gdk_set_allowed_backends("wayland");
        g_set_application_name("Clashy");
        if (curl_global_init(CURL_GLOBAL_DEFAULT)) throw runtime_error("Could not initialize HTTP.");
        Ref<AdwApplication> application(adw_application_new(app_id,G_APPLICATION_HANDLES_COMMAND_LINE));
        App app(application.get());
        on<int,GApplicationCommandLine*>(application.get(),"command-line",
            [&app](auto line) { return command(app,line); });
        on(application.get(),"activate",[&app] { if (app.client) app.open(); });
        auto signal = +[](gpointer data) -> gboolean {
            static_cast<App*>(data)->quit();
            return G_SOURCE_CONTINUE;
        };
        auto term = g_unix_signal_add(SIGTERM,signal,&app);
        auto interrupt = g_unix_signal_add(SIGINT,signal,&app);
        auto status = g_application_run(G_APPLICATION(application.get()),argc,argv);
        g_source_remove(term);
        g_source_remove(interrupt);
        app.client.reset();
        app.tray.reset();
        if (app.window) gtk_window_destroy(app.window);
        curl_global_cleanup();
        if (app.failed) status = 1;
        finish(status);
        return status;
    } catch (std::exception const& error) {
        fprintf(stderr,"%s\n",error.what());
        finish(1);
        return 1;
    }
}
