#pragma once
#include "Storage.hpp"
#include <clashy/desktop/platform.hpp>
#include <deque>
#include <mutex>
#include <thread>

namespace clashy {
class Core final : public CoreBackend {
public:
    Core();
    Core(Core const&) = delete;
    ~Core() override;
    void start(fs::path const& binary, fs::path const& directory, std::string_view source,
               Settings const& settings, std::stop_token cancellation) override;
    void stop() noexcept override;
    HANDLE process() const { return child.get(); }
    void set_tun(bool enabled, std::stop_token cancellation) override;
    bool tun_healthy() const override;
    HANDLE tun_event() const;
    std::string compile(std::string_view source, Settings const& settings) const override;
    void reload(std::string_view yaml, std::stop_token cancellation) override;
    void accept(std::string yaml) override { running_config = std::move(yaml); pending_reload = false; }
    void restore(int previous_mode, std::stop_token cancellation) override;
    void mode(int index) override;
    void select(wstring const& group, wstring const& target) override;
    void close(wstring const& id) override;
    CoreStatus status(ConfigOptions const& options) override;
    ProxyCatalog proxies() override;
    LatencyRequest check(wstring const& name, Target const& target, Group const& group) const override;
    bool owns_listener(int number, wstring const& host = L"127.0.0.1") const override;
    Traffic connections(bool details) override;
    std::vector<Rule> rules() override;
    std::vector<wstring> logs() override;
    void clear_logs() override;
    void record(wstring line) override;

private:
    struct TunSession;
    std::unique_ptr<TunSession> tunnel;
    fs::path binary_path, working_directory;
    bool tun_requested{}, pending_reload{};
    uint16_t port{};
    wstring secret;
    std::string running_config;
    winrt::handle job, child;
    std::mutex log_mutex;
    std::deque<wstring> history;
    std::jthread reader;

    void read_logs(HANDLE pipe);
    void launch(std::stop_token cancellation);
    void close_child() noexcept;
    void apply(std::string_view yaml);
    void enable_tun(std::stop_token cancellation);
    void disable_tun();
    bool tun_enabled();
    std::string request(wstring const& path, PCWSTR verb = L"GET", std::string_view body = {}, int timeout = 3500);
    JsonObject get(wstring const& path);
};
}
