#pragma once
#include "client.hpp"
#include <filesystem>
#include <stop_token>

namespace clashy {
namespace fs = std::filesystem;

// Implemented by each application. Only the worker and its download/latency
// threads enter this interface. UI updates go through Client::Publish.
struct ClientThread {
    ClientThread();
    ~ClientThread();
    ClientThread(ClientThread const&) = delete;
};

wstring error_text();
std::string utf8(wstring const&);
fs::path native_path(wstring const&);
fs::path data_path();
fs::path settings_path();
fs::path subscription_path();
fs::path proxy_path();
fs::path bundled_core();
bool is_executable(fs::path const&);
void reveal_file(fs::path const&);
bool login_enabled();
void set_login(bool);
wstring random_id();
std::string read_file(fs::path const&);
void write_file(fs::path const&, std::string_view);
Settings read_settings(fs::path const&);
void write_settings(fs::path const&, Settings const&);
std::string fetch(wstring const& source, bool directly);
wstring bypass_patterns(wstring const& text);

class SystemProxy {
public:
    explicit SystemProxy(fs::path backup) : file(std::move(backup)) {}
    bool active() const { return fs::exists(file); }
    void enable(State const& state, wstring const& bypass);
    void restore();
private:
    fs::path file;
};

// Value type. Already submitted checks can outlive the active controller.
struct LatencyRequest {
    wstring name, path, secret, url;
    uint16_t port;
    int run() const;
};

struct CoreBackend {
    virtual ~CoreBackend() = default;
    virtual void start(fs::path const&, fs::path const&, std::string const&,
                       Settings const&, std::stop_token) = 0;
    virtual void stop() noexcept = 0;
    virtual std::string compile(std::string const&, Settings const&) const = 0;
    virtual void reload(std::string const&) = 0;
    virtual void accept(std::string) = 0;
    virtual void restore(int previous_mode) = 0;
    virtual void mode(int index) = 0;
    virtual void select(wstring const& group, wstring const& target) = 0;
    virtual void close(wstring const& id) = 0;
    virtual void status(State&, Options const&) = 0;
    virtual LatencyRequest check(wstring const&, Target const&, Group const&) const = 0;
    virtual bool groups(State&) = 0;
    virtual bool owns_listener(int, wstring const&) const = 0;
    virtual Traffic connections(bool details) = 0;
    virtual std::vector<Rule> rules() = 0;
    virtual std::vector<wstring> logs() = 0;
    virtual void clear_logs() = 0;
    virtual void record(wstring) = 0;
};

struct EventLoop {
    using Launch = Client::Launch;
    virtual ~EventLoop() = default;
    virtual bool primary(Launch) = 0;
    virtual void notify() = 0;
    virtual void reset() = 0;
    virtual void pause() = 0;
    virtual bool exited() = 0;
    // Wake for a job, core exit or platform command. Negative means no timer.
    virtual std::optional<Launch> wait(std::chrono::milliseconds) = 0;
};

struct Services {
    std::unique_ptr<CoreBackend> core;
    std::unique_ptr<EventLoop> events;
};
Services make_services();
}
