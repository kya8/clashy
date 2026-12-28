#pragma once
#include "model.hpp"
#include <functional>
#include <memory>

namespace clashy {
// The service owns the process and serializes all controller and disk I/O.
class Client {
public:
    struct Worker;
    using Job = std::function<void(Worker&)>;
    using Publish = std::function<void(Update)>;

    enum class Launch { minimized = -1, open, rule, global, direct, proxy_on, proxy_off };
    Client(Publish publish, Launch launch);
    ~Client();
    // Accepted jobs reply on the worker. A closed client rejects submissions immediately.
    using Reply = std::function<void(wstring)>;
    void submit(Job action, Reply reply = {});
    uint64_t observe(Monitor monitor, RuleQuery query = {}, bool reload = true);
    void shutdown(bool force = false);
    void resume();
    static Job login(bool enabled);
    static Job check_login();
    static Job clear_logs();
    static Job test(wstring group, std::vector<wstring> names);
    static Job set_proxy(bool enabled);
    static Job duplicate(wstring id);
    static Job reveal(wstring id);
    static Job refresh_all();

    static Job toggle_core();
    static Job toggle_proxy();
    static Job set_tun(bool enabled);
    static Job manage_tun(bool install);
    static Job set_mode(int index);
    static Job select(wstring group, wstring target);
    static Job close_connections(std::vector<wstring> ids);
    static Job close_all();
    static Job save_subscription(wstring id, wstring name, wstring source, int64_t hours, Assignments assigned);
    static Job refresh(wstring id);
    static Job activate(wstring id);
    static Job remove(wstring id);
    static Job test_overwrite(Overwrite item);
    static Job save_overwrite(Overwrite item);
    static Job remove_overwrite(wstring id);
    static Job configure(Options options);
    static Job preferences(Preferences value);

private:
    std::unique_ptr<Worker> worker;
};
}
