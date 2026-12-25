#pragma once
#include "Storage.hpp"
#include <deque>
#include <mutex>
#include <thread>

namespace clashy {
wstring random_id();
std::string fetch(wstring const& source, bool directly);

struct LatencyRequest {
    wstring name, path, secret, url;
    uint16_t port;
    int run() const;
};

class Core {
public:
    Core() = default;
    Core(Core const&) = delete;
    ~Core() { stop(); }
    void start(fs::path const& binary, fs::path const& directory, std::string const& source,
               Settings const& settings, std::stop_token cancellation);
    void stop() noexcept;
    HANDLE process() const { return child.get(); }
    std::string compile(std::string const& source, Settings const& settings) const;
    void reload(std::string const& yaml);
    void accept(std::string yaml) { running_config = std::move(yaml); }
    void restore(int previous_mode);
    void mode(int index);
    void select(wstring const& group, wstring const& target);
    void close(wstring const& id);
    void status(State& state, Options const& options);
    LatencyRequest check(wstring const& name, Target const& target, Group const& group) const;
    bool groups(State& state);
    bool owns_listener(int number, wstring const& host = L"127.0.0.1") const;
    Traffic connections(bool details);
    std::vector<Rule> rules();
    std::vector<wstring> logs();
    void clear_logs();
    void record(wstring line);

private:
    uint16_t port{};
    wstring secret;
    std::string running_config;
    winrt::handle job, child;
    std::mutex log_mutex;
    std::deque<wstring> history;
    std::jthread reader;

    void read_logs(HANDLE pipe);
    std::string request(wstring const& path, PCWSTR verb = L"GET", std::string_view body = {});
    JsonObject get(wstring const& path);
};
}
