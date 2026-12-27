#pragma once
#include "Storage.hpp"
#include <clashy/desktop/platform.hpp>
#include <deque>
#include <mutex>
#include <thread>

namespace clashy {
class Core final : public CoreBackend {
public:
    Core() = default;
    Core(Core const&) = delete;
    ~Core() override { stop(); }
    void start(fs::path const& binary, fs::path const& directory, std::string_view source,
               Settings const& settings, std::stop_token cancellation) override;
    void stop() noexcept override;
    HANDLE process() const { return child.get(); }
    std::string compile(std::string_view source, Settings const& settings) const override;
    void reload(std::string_view yaml) override;
    void accept(std::string yaml) override { running_config = std::move(yaml); }
    void restore(int previous_mode) override;
    void mode(int index) override;
    void select(wstring const& group, wstring const& target) override;
    void close(wstring const& id) override;
    void status(State& state, Options const& options) override;
    LatencyRequest check(wstring const& name, Target const& target, Group const& group) const override;
    bool groups(State& state) override;
    bool owns_listener(int number, wstring const& host = L"127.0.0.1") const override;
    Traffic connections(bool details) override;
    std::vector<Rule> rules() override;
    std::vector<wstring> logs() override;
    void clear_logs() override;
    void record(wstring line) override;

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
