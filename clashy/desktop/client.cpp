#include "platform.hpp"
#include <clashy/configuration.hpp>
#include <condition_variable>
#include <deque>
#include <future>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>

namespace clashy {
using namespace std::chrono_literals;
using std::runtime_error;

namespace {
void discard(fs::path const& path) {
    std::error_code ignored;
    fs::remove(path, ignored);
}

Subscription& find(Settings& settings, wstring const& id) {
    auto it = std::ranges::find(settings.subscriptions, id, &Subscription::id);
    if (it == settings.subscriptions.end()) throw runtime_error("Select a subscription first.");
    return *it;
}

template<class F>
auto background(F work) {
    return std::async(std::launch::async, [work = std::move(work)] {
        [[maybe_unused]] ClientThread thread;
        return work();
    });
}

double now() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
}

struct Client::Worker {
    Publish publish;
    fs::path settings_file = settings_path();
    fs::path subscriptions = subscription_path();
    SystemProxy proxy{proxy_path()};
    Services services = make_services();
    CoreBackend& core = *services.core;
    EventLoop& events = *services.events;
    State state;
    struct Test {
        wstring name, url;
        std::future<int> result;
    };
    struct Refresh {
        wstring id;
        std::future<std::string> result;
    };
    std::deque<LatencyRequest> tests;
    std::vector<Test> checks;
    std::deque<wstring> refreshes;
    std::vector<Refresh> downloads;
    wstring refresh_errors;
    std::mutex mutex;
    std::condition_variable quit_decision;
    struct Work {
        Job action;
        Reply reply;
    };
    std::deque<Work> jobs;
    // Keep the current reply until its state update has been published.
    Reply active_reply;
    bool quitting{}, force_quit{};
    wstring closed_reason;
    std::stop_source cancellation;
    Monitor requested = Monitor::none;
    RuleQuery requested_rules;
    bool reload_rules{};
    std::optional<RuleBrowser> rules;
    uint64_t generation{};
    std::jthread thread;

    Worker(Publish callback, Launch launch) : publish(std::move(callback)) {
        thread = std::jthread([this, launch] {
            [[maybe_unused]] ClientThread apartment;
            try { run(launch); }
            catch (...) {
                Update failure;
                failure.error = L"Clashy could not continue. " + error_text();
                if (state.running) {
                    try { proxy.restore(); } catch (...) { failure.error += L" " + error_text(); }
                    stopped();
                }
                finish(std::move(failure));
            }
        });
    }

    void finish(Update update) {
        std::deque<Work> pending;
        {
            std::scoped_lock lock(mutex);
            closed_reason = update.error.empty() ? L"Clashy is shutting down." : update.error;
            pending.swap(jobs);
        }
        if (active_reply) std::exchange(active_reply, {})(closed_reason);
        for (auto& work : pending)
            if (work.reply) work.reply(closed_reason);
        update.shutdown = true;
        publish(std::move(update));
    }

    fs::path cache(wstring const& id) const { return subscriptions / native_path(id + L".yaml"); }
    void save() { write_settings(settings_file, state.settings); }
    void announce(Update& update) {
        auto const& path = state.settings.options.executable;
        state.bundled_core_available = is_executable(bundled_core());
        state.binary_available = path.empty() ? state.bundled_core_available : is_executable(native_path(path));
        state.proxy = proxy.active();
        update.state = state;
    }

    void connect(Settings const& settings) {
        auto status = core.status(settings.options);
        auto proxies = core.proxies();
        state.status = std::move(status);
        state.proxies = std::move(proxies);
        auto const* sub = settings.current();
        if (!sub) return;
        auto const& selections = sub->selections;
        for (auto& group : state.proxies.groups) {
            if (cancellation.stop_requested()) break;
            auto it = selections.find(group.name);
            if (group.manual() && it != selections.end() && it->second != group.target &&
                std::ranges::find(group.targets, it->second) != group.targets.end()) {
                try {
                    core.select(group.name, it->second);
                    group.target = it->second;
                } catch (...) { core.record(L"Could not restore " + group.name + L": " + error_text()); }
            }
        }
    }

    void cancel_checks() {
        tests.clear();
        state.testing.clear();
        // In-flight requests own only a snapshot of the old controller.
        for (auto& check : checks) check.name.clear();
    }

    void verify_proxy() {
        if (!state.running) throw runtime_error("Start the Clash core before enabling the system proxy.");
        auto const& status = state.status;
        if (!status.proxy_error.empty()) throw runtime_error(utf8(status.proxy_error));
        if (!status.ports.enabled()) throw runtime_error("Enable a local proxy listener first.");
        auto [http, socks] = status.ports;
        if ((http && !core.owns_listener(http, status.host)) ||
            (socks && !core.owns_listener(socks, status.host)))
            throw runtime_error("Clash does not own the configured proxy listener. Check for port conflicts.");
    }

    void enable_proxy(wstring const& bypass) {
        verify_proxy();
        proxy.enable(state.status, bypass);
    }

    void stopped() {
        cancel_checks();
        core.stop();
        state.running = false;
        state.tun = false;
        state.tun_transition.clear();
        state.tun_error.clear();
        state.status = {};
        state.proxies = {};
        rules.reset();
        state.rule_count.reset();
    }

    void transition(wstring text) {
        state.transition = std::move(text);
        Update update;
        announce(update);
        publish(std::move(update));
    }

    void attach_tun(bool enable, int previous_mode) {
        cancel_checks();
        rules.reset();
        state.rule_count.reset();
        core.set_tun(enable, cancellation.get_token());
        connect(state.settings);
        // The mode may have been patched since the last full configuration.
        if (previous_mode >= 0 && state.status.mode != previous_mode) {
            core.mode(previous_mode);
            state.status = core.status(state.settings.options);
            if (state.status.mode != previous_mode) throw runtime_error("Could not restore the routing mode.");
        }
        if (proxy.active()) verify_proxy();
        if (enable && !core.tun_healthy()) throw runtime_error("The TUN helper disconnected.");
        state.tun = enable;
    }

    void recover_tun(wstring reason, int previous_mode) {
        // Never apply launch preferences during recovery. In particular the
        // user may have changed System Proxy independently since launch.
        state.tun = false;
        state.tun_transition = L"Stopping";
        Update pending;
        announce(pending);
        publish(std::move(pending));
        Update notice;
        notice.notice = Update::Notice::tun;
        try {
            attach_tun(false, previous_mode);
        } catch (...) {
            reason += L" Could not restore Clash. " + error_text();
            stopped();
            state.failed = true;
            state.settings.resume = false;
            try { proxy.restore(); save(); } catch (...) { reason += L" " + error_text(); }
        }
        state.tun_transition.clear();
        state.tun_error = L"TUN is off. " + reason;
        state.tun_helper = tun_helper_status();
        core.record(state.tun_error);
        notice.error = state.tun_error;
        announce(notice);
        publish(std::move(notice));
    }

    void set_tun(bool enable) {
        if (state.tun == enable) return;
        if (!state.running) throw runtime_error("Start the Clash core before enabling TUN.");
        auto previous_mode = state.status.mode;
        state.tun_error.clear();
        state.tun_transition = enable ? L"Starting" : L"Stopping";
        Update update;
        announce(update);
        publish(std::move(update));
        try {
            attach_tun(enable, previous_mode);
            if (enable) state.tun_helper = tun_helper_status();
            state.tun_transition.clear();
            core.record(enable ? L"Enabled TUN" : L"Disabled TUN");
        } catch (...) {
            recover_tun(error_text(), previous_mode);
        }
    }

    void start() {
        auto const* sub = state.settings.current();
        if (!sub) throw runtime_error("Add a subscription first.");
        auto const& options = state.settings.options;
        auto binary = options.executable.empty() ? bundled_core() : native_path(options.executable);
        transition(L"Starting");
        state.failed = false;
        core.record(L"Starting Clash with " + sub->name);
        try {
            core.start(binary, data_path() / "core", read_file(cache(sub->id)), state.settings, cancellation.get_token());
            connect(state.settings);
            state.running = true;
            state.transition.clear();
            state.settings.resume = true;
            state.settings.keep_proxy = false;
            save();
        } catch (...) {
            stopped();
            state.settings.resume = false;
            state.transition.clear();
            state.failed = true;
            proxy.restore();
            save();
            throw;
        }
        if (state.settings.preferences.enable_tun && !cancellation.stop_requested()) set_tun(true);
        if (state.running && (state.settings.preferences.enable_proxy || proxy.active())) {
            try { enable_proxy(state.settings.preferences.bypass); }
            catch (...) { proxy.restore(); throw; }
        }
    }

    void apply(Settings next, bool reload, std::optional<std::string_view> upstream = {}) {
        std::string yaml;
        if (reload) {
            if (upstream) yaml = core.compile(*upstream, next);
            else if (auto sub = next.current()) yaml = core.compile(read_file(cache(sub->id)), next);
            else yaml = core.compile("rules: ['MATCH,DIRECT']", next);
        }
        auto previous_mode = state.status.mode;
        bool changed_proxy = false;
        bool live = state.running && reload;
        try {
            if (live) {
                cancel_checks();
                rules.reset();
                state.rule_count.reset();
                core.reload(yaml, cancellation.get_token());
                connect(next);
                if (state.tun && !core.tun_healthy()) throw runtime_error("The TUN helper disconnected.");
            }
            // A retained desktop proxy must accept new bypasses before we save them.
            if ((live || next.preferences.bypass != state.settings.preferences.bypass) && proxy.active()) {
                enable_proxy(next.preferences.bypass);
                changed_proxy = true;
            }
            write_settings(settings_file, next);
            state.settings = std::move(next);
            if (live) core.accept(std::move(yaml));
        } catch (...) {
            try {
                if (live) {
                    core.restore(previous_mode, cancellation.get_token());
                    connect(state.settings);
                    if (state.tun && !core.tun_healthy()) throw runtime_error("The TUN helper disconnected.");
                }
                if (changed_proxy) enable_proxy(state.settings.preferences.bypass);
            } catch (...) {
                if (live && state.tun) {
                    recover_tun(L"Could not restore the previous tunnel. " + error_text(), previous_mode);
                    if (state.running && changed_proxy) enable_proxy(state.settings.preferences.bypass);
                } else {
                    stopped();
                    proxy.restore();
                    throw runtime_error("Could not restore the running configuration. Clash was stopped.");
                }
            }
            throw;
        }
    }

    void apply_overwrites(Settings next) {
        bool changed = !state.settings.same_overwrites(next);
        apply(std::move(next), changed);
    }

    void install(Subscription sub, std::string_view text) {
        auto id = sub.id;
        Settings next = state.settings;
        sub.updated = now();
        sub.id = random_id();
        auto file = cache(sub.id);
        auto name = sub.name;
        auto change = next.install(std::move(sub), id);
        if (change == SubscriptionChange::store) validate_yaml(text);
        // Publish the new cache revision only after a successful apply.
        write_file(file, text);
        try { apply(std::move(next), change == SubscriptionChange::reload, text); }
        catch (...) { discard(file); throw; }
        state.failures.erase(id);
        if (!id.empty()) discard(cache(id));
        core.record(L"Saved subscription " + name);
    }

    void process_checks(Update& update) {
        bool changed = false;
        std::erase_if(checks, [&](Test& check) {
            if (check.result.wait_for(0s) != std::future_status::ready) return false;
            if (check.name.empty()) return true;
            int delay = 0;
            try { delay = check.result.get(); } catch (...) {}
            auto& targets = state.proxies.targets;
            if (auto it = targets.find(check.name); it != targets.end()) {
                it->second.delay = delay;
                it->second.history[check.url] = delay;
            }
            state.testing.erase(check.name);
            changed = true;
            return true;
        });
        while (checks.size() < 4 && !tests.empty()) {
            auto job = std::move(tests.front());
            tests.pop_front();
            checks.push_back({job.name, job.url, background([job = std::move(job)] { return job.run(); })});
        }
        if (changed) announce(update);
    }

    double refresh_deadline(Subscription const& sub) const {
        auto last = sub.updated;
        if (auto it = state.failures.find(sub.id); it != state.failures.end())
            last = std::max(last, it->second.time);
        return last + 3600.0 * static_cast<double>(sub.hours);
    }

    void process_downloads(Update& update) {
        bool changed = false;
        std::erase_if(downloads, [&](Refresh& download) {
            if (download.result.wait_for(0s) != std::future_status::ready) return false;
            auto& items = state.settings.subscriptions;
            auto it = std::ranges::find(items, download.id, &Subscription::id);
            // A removed or superseded cache revision has no authority to publish.
            if (it == items.end()) return true;
            auto sub = *it;
            try { install(sub, download.result.get()); }
            catch (...) {
                auto reason = error_text();
                state.failures[sub.id] = {now(), reason};
                refresh_errors += sub.name + L" — " + reason + L"\n";
                core.record(L"Refresh failed for " + sub.name + L". " + reason);
            }
            changed = true;
            return true;
        });
        while (!refreshes.empty() && downloads.size() < 4) {
            auto id = std::move(refreshes.front());
            refreshes.pop_front();
            auto& items = state.settings.subscriptions;
            auto it = std::ranges::find(items, id, &Subscription::id);
            if (it == items.end()) continue;
            auto direct = state.settings.preferences.direct_fetch;
            downloads.push_back({std::move(id), background([source = it->source, direct] {
                return fetch(source, direct);
            })});
        }
        if (downloads.empty() && refreshes.empty()) {
            if (!refresh_errors.empty()) {
                update.error = L"Subscription refresh failed\n" + std::exchange(refresh_errors, {});
                update.notice = Update::Notice::refresh;
            }
            changed |= state.refreshing;
            state.refreshing = false;
        }
        if (changed) announce(update);
    }

    void view(Update& update, Monitor monitor, RuleQuery const& query) {
        if (monitor == Monitor::logs) update.log = core.logs();
        if (!state.running) return;
        if (monitor == Monitor::groups) {
            auto proxies = core.proxies();
            if (state.proxies != proxies) {
                state.proxies = std::move(proxies);
                announce(update);
            }
        }
        if (monitor == Monitor::totals || monitor == Monitor::connections) update.traffic = core.connections(monitor == Monitor::connections);
        if (monitor == Monitor::rules) {
            if (!rules) rules.emplace(core.rules());
            update.rules = rules->page(query);
            if (state.rule_count != update.rules->total) {
                state.rule_count = update.rules->total;
                announce(update);
            }
        }
    }

    void run(Launch launch) {
        Update initial;
        if (!events.primary(launch)) {
            finish(std::move(initial));
            return;
        }

        fs::create_directories(subscriptions);
        state.settings = read_settings(settings_file);
        if (!state.settings.keep_proxy) proxy.restore();
        else {
            state.settings.keep_proxy = false;
            save();
        }
        state.login = login_enabled();
        state.tun_helper = tun_helper_status();
        bool resume = state.settings.resume;
        initial.completed = !resume;
        announce(initial);
        publish(std::move(initial));
        if (resume) {
            std::scoped_lock lock(mutex);
            jobs.push_front({Client::toggle_core(), {}});
        }

        using clock = std::chrono::steady_clock;
        auto next = clock::time_point::max();
        uint64_t seen{};
        for (;;) {
            Update update;
            Work work;
            Monitor monitor;
            bool quit, force, reload;
            RuleQuery query;
            {
                std::scoped_lock lock(mutex);
                quit = quitting;
                force = force_quit;
                monitor = requested;
                query = requested_rules;
                reload = std::exchange(reload_rules, false);
                update.generation = generation;
            }
            if (reload || monitor != Monitor::rules) rules.reset();
            if (quit) {
                try {
                    if (state.settings.preferences.restore_proxy) proxy.restore();
                    state.settings.keep_proxy = proxy.active();
                    state.settings.resume = state.running;
                    save();
                } catch (...) {
                    if (!force) {
                        update.error = error_text();
                        update.confirm_quit = true;
                        publish(std::move(update));
                        std::unique_lock lock(mutex);
                        quit_decision.wait(lock, [&] { return force_quit || !quitting; });
                        continue;
                    }
                }
                stopped();
                finish(std::move(update));
                return;
            }

            bool exited = state.running && events.exited();
            if (state.tun && (exited || !core.tun_healthy())) {
                recover_tun(exited ? L"Clash exited unexpectedly." : L"The TUN helper disconnected.",
                            state.status.mode);
                next = clock::now();
                continue;
            }
            if (exited) {
                stopped();
                state.settings.resume = false;
                state.failed = true;
                update.notice = Update::Notice::core_exit;
                update.error = L"Clash exited unexpectedly. Check Logs for details.";
                try { proxy.restore(); save(); }
                catch (...) { update.error += L" " + error_text(); }
                core.record(update.error);
                announce(update);
                publish(std::move(update));
                continue;
            }

            if (monitor != Monitor::groups && (!state.proxies.targets.empty() || !state.testing.empty())) {
                cancel_checks();
                state.proxies.targets.clear();
                announce(update);
            }
            process_checks(update);
            process_downloads(update);
            if (update.state) {
                auto current = update.generation;
                publish(std::move(update));
                update = {};
                update.generation = current;
                if (state.testing.empty()) next = clock::now();
            }
            double due = std::numeric_limits<double>::max();
            Subscription const* pending{};
            for (auto const& sub : state.settings.subscriptions) {
                if (sub.hours <= 0 || !downloads.empty()) continue;
                auto when = refresh_deadline(sub);
                if (when < due) { due = when; pending = &sub; }
            }
            {
                std::scoped_lock lock(mutex);
                if (quitting) continue;
                if (!jobs.empty()) {
                    work = std::move(jobs.front());
                    jobs.pop_front();
                }
            }
            if (!work.action && pending && due <= now()) {
                refreshes.push_back(pending->id);
                continue;
            }
            if (work.action) {
                active_reply = std::move(work.reply);
                state.tun_helper_result.clear();
                update.completed = true;
                try {
                    work.action(*this);
                } catch (...) {
                    update.error = error_text();
                    core.record(update.error);
                }
                wstring error;
                if (active_reply) error.swap(update.error);
                announce(update);
                publish(std::move(update));
                if (active_reply) std::exchange(active_reply, {})(std::move(error));
                next = clock::now();
                continue;
            }

            // No UI polling or connection snapshot is retained by a hidden window.
            if (seen != update.generation || next <= clock::now()) {
                seen = update.generation;
                try { view(update, monitor, query); }
                catch (...) { update.error = error_text(); }
                if (update.log || update.traffic || update.rules || update.state || !update.error.empty())
                    publish(std::move(update));
                next = clock::time_point::max();
                if (monitor == Monitor::logs || (state.running && (monitor == Monitor::totals || monitor == Monitor::connections)))
                    next = clock::now() + 2s;
                if (state.running && monitor == Monitor::groups) next = clock::now() + 5s;
                continue;
            }
            auto timeout = next == clock::time_point::max() ? -1ms :
                std::max(1ms, std::chrono::duration_cast<std::chrono::milliseconds>(next - clock::now()));
            if (pending) {
                auto delay = std::chrono::ceil<std::chrono::milliseconds>(
                    std::chrono::duration<double>{std::clamp(due - now(), 0.001, 3600.0)});
                if (timeout < 0ms || timeout > delay) timeout = delay;
            }
            if ((!checks.empty() || !downloads.empty()) && (timeout < 0ms || timeout > 120ms))
                timeout = 120ms;
            if (auto signal = events.wait(timeout)) {
                auto command = *signal;
                if (command == Launch::open) update.open = true;
                else {
                    try {
                        if (command <= Launch::direct)
                            Client::set_mode(static_cast<int>(command) - static_cast<int>(Launch::rule))(*this);
                        else Client::set_proxy(command == Launch::proxy_on)(*this);
                    } catch (...) { update.error = error_text(); update.open = true; }
                    announce(update);
                    next = clock::now();
                }
                publish(std::move(update));
            }
        }
    }
};

Client::Client(Publish publish, Launch launch)
    : worker(std::make_unique<Worker>(std::move(publish), launch)) {}
Client::~Client() { shutdown(true); }

void Client::submit(Job action, Reply reply) {
    std::unique_lock lock(worker->mutex);
    if (!worker->closed_reason.empty() || worker->quitting) {
        auto reason = worker->closed_reason;
        lock.unlock();
        if (reply) reply(reason.empty() ? L"Clashy is shutting down." : std::move(reason));
        return;
    }
    worker->jobs.push_back({std::move(action), std::move(reply)});
    worker->events.notify();
}

uint64_t Client::observe(Monitor monitor, RuleQuery query, bool reload) {
    std::scoped_lock lock(worker->mutex);
    worker->requested = monitor;
    worker->requested_rules = std::move(query);
    worker->reload_rules |= reload;
    worker->events.notify();
    return ++worker->generation;
}

void Client::resume() {
    std::scoped_lock lock(worker->mutex);
    worker->quitting = false;
    worker->cancellation = {};
    worker->quit_decision.notify_one();
    worker->events.notify();
}

void Client::shutdown(bool force) {
    std::scoped_lock lock(worker->mutex);
    if (!worker->closed_reason.empty()) return;
    worker->quitting = true;
    worker->cancellation.request_stop();
    worker->force_quit = force;
    worker->quit_decision.notify_one();
    worker->events.notify();
}

Client::Job Client::toggle_core() {
    return [](Worker& w) {
        if (!w.state.running) return w.start();
        if (w.state.settings.preferences.restore_proxy) w.proxy.restore();
        w.transition(L"Stopping");
        w.stopped();
        w.state.transition.clear();
        w.state.settings.resume = false;
        w.save();
        w.core.record(L"Stopped Clash");
    };
}

Client::Job Client::login(bool enabled) {
    return [enabled](Worker& w) {
        set_login(enabled);
        w.state.login = login_enabled();
    };
}

Client::Job Client::check_login() {
    return [](Worker& w) { w.state.login = login_enabled(); };
}

Client::Job Client::clear_logs() { return [](Worker& w) { w.core.clear_logs(); }; }

Client::Job Client::test(wstring group, std::vector<wstring> names) {
    return [group = std::move(group), names = std::move(names)](Worker& w) {
        auto const& [groups, targets] = w.state.proxies;
        auto it = std::ranges::find(groups, group, &Group::name);
        if (it == groups.end()) return;
        for (auto const& name : names) {
            auto target = targets.find(name);
            if (target == targets.end() || !target->second.endpoint ||
                !w.state.testing.insert(name).second) continue;
            w.tests.push_back(w.core.check(name, target->second, *it));
        }
    };
}

Client::Job Client::set_proxy(bool enabled) {
    return [enabled](Worker& w) {
        if (!enabled) w.proxy.restore();
        else w.enable_proxy(w.state.settings.preferences.bypass);
    };
}

Client::Job Client::toggle_proxy() {
    return [](Worker& w) { set_proxy(!w.proxy.active())(w); };
}

Client::Job Client::set_tun(bool enabled) {
    return [enabled](Worker& w) { w.set_tun(enabled); };
}

Client::Job Client::manage_tun(bool install) {
    return [install](Worker& w) {
        auto& helper = w.state.tun_helper;
        auto& result = w.state.tun_helper_result;
        if (w.state.tun) throw runtime_error("Turn off TUN before changing the helper.");
        bool update = install && helper.installed;
        try {
            manage_tun_helper(install);
        } catch (...) {
            // An installer may replace the helper before a later step fails.
            helper = tun_helper_status();
            auto action = !install ? "remove" : update ? "update" : "install";
            throw runtime_error(std::format("Could not {} the TUN helper. {}", action, utf8(error_text())));
        }
        helper = tun_helper_status();
        if (install && (!helper.installed || helper.version.empty()))
            throw runtime_error("Could not verify the installed TUN helper version.");
        if (!install && helper.installed)
            throw runtime_error("The TUN helper is still installed.");
        w.state.tun_error.clear();
        result = !install ? L"TUN helper removed." : update ? L"TUN helper updated." : L"TUN helper installed.";
        w.core.record(result);
    };
}

Client::Job Client::set_mode(int index) {
    return [index](Worker& w) {
        auto next = w.state.settings;
        next.options.mode = routing_mode(index);
        if (!w.state.running) return w.apply(std::move(next), true);
        try {
            w.core.mode(index);
            auto status = w.core.status(next.options);
            if (status.mode != index) throw runtime_error("Clash did not apply the routing mode.");
            w.apply(std::move(next), false);
            w.state.status = std::move(status);
        } catch (...) {
            w.core.mode(w.state.status.mode);
            throw;
        }
        w.core.record(L"Routing mode changed to " + wstring(modes.at(index)));
    };
}

Client::Job Client::select(wstring group, wstring target) {
    return [group = std::move(group), target = std::move(target)](Worker& w) {
        auto& groups = w.state.proxies.groups;
        auto item = std::ranges::find(groups, group, &Group::name);
        if (item == groups.end() || !item->manual() ||
            std::ranges::find(item->targets, target) == item->targets.end())
            throw runtime_error("This proxy is no longer available. Refresh the group and try again.");
        auto next = w.state.settings;
        find(next, next.active).selections[group] = target;
        w.core.select(group, target);
        try { w.apply(std::move(next), false); }
        catch (...) {
            w.core.select(group, item->target);
            throw;
        }
        item->target = target;
    };
}

Client::Job Client::close_connections(std::vector<wstring> ids) {
    return [ids = std::move(ids)](Worker& w) {
        for (auto const& id : ids) {
            {
                std::scoped_lock lock(w.mutex);
                if (w.quitting) break;
            }
            if (id.empty()) throw runtime_error("Invalid connection ID.");
            w.core.close(id);
        }
    };
}

Client::Job Client::close_all() { return [](Worker& w) { w.core.close(L""); }; }

Client::Job Client::save_subscription(wstring id, wstring name, wstring source, int64_t hours, Assignments assigned) {
    auto trim = [](wstring& text) {
        text.erase(0, text.find_first_not_of(L" \t\r\n"));
        text.erase(text.find_last_not_of(L" \t\r\n") + 1);
    };
    trim(name);
    trim(source);
    return [=](Worker& w) {
        if (name.empty() || source.empty()) throw runtime_error("Enter a name and a subscription source.");
        if (hours < 0) throw runtime_error("Enter a nonnegative refresh interval.");
        w.state.settings.validate_assignments(assigned);
        auto sub = id.empty() ? Subscription{} : find(w.state.settings, id);
        sub.name = name;
        sub.hours = hours;
        sub.overwrites = assigned;
        if (!id.empty() && sub.source == source) {
            // Editing assignments must also work with an offline subscription.
            auto next = w.state.settings;
            find(next, id) = std::move(sub);
            w.apply_overwrites(std::move(next));
        } else {
            sub.source = source;
            w.install(std::move(sub), fetch(source, w.state.settings.preferences.direct_fetch));
        }
    };
}

Client::Job Client::refresh(wstring id) {
    return [id](Worker& w) {
        auto sub = find(w.state.settings, id);
        w.install(sub, fetch(sub.source, w.state.settings.preferences.direct_fetch));
    };
}

Client::Job Client::refresh_all() {
    return [](Worker& w) {
        if (w.state.refreshing) return;
        for (auto const& sub : w.state.settings.subscriptions) {
            if (std::ranges::find(w.downloads, sub.id, &Worker::Refresh::id) == w.downloads.end())
                w.refreshes.push_back(sub.id);
        }
        w.state.refreshing = true;
    };
}

Client::Job Client::duplicate(wstring id) {
    return [id](Worker& w) {
        auto next = w.state.settings;
        auto copy = find(next, id);
        copy.id = random_id();
        copy.name += L" copy";
        auto destination = w.cache(copy.id);
        next.subscriptions.push_back(std::move(copy));
        fs::copy_file(w.cache(id), destination);
        try { w.apply(std::move(next), false); }
        catch (...) { discard(destination); throw; }
    };
}

Client::Job Client::reveal(wstring id) {
    return [id](Worker& w) {
        auto file = w.cache(find(w.state.settings, id).id);
        if (!fs::is_regular_file(file)) throw runtime_error("Refresh this subscription to download a new copy.");
        reveal_file(file);
    };
}

Client::Job Client::activate(wstring id) {
    return [id](Worker& w) {
        auto next = w.state.settings;
        next.active = find(next, id).id;
        w.apply(std::move(next), true);
    };
}

Client::Job Client::remove(wstring id) {
    return [id](Worker& w) {
        auto next = w.state.settings;
        auto change = next.remove_subscription(id);
        if (change == SubscriptionChange::missing) return;
        if (change == SubscriptionChange::stop) {
            w.proxy.restore();
            w.stopped();
        }
        w.apply(std::move(next), change == SubscriptionChange::reload);
        w.state.failures.erase(id);
        discard(w.cache(id));
    };
}

Client::Job Client::test_overwrite(Overwrite item) {
    return [item = std::move(item)](Worker& w) mutable {
        auto next = w.state.settings;
        if (!next.current()) throw runtime_error("Add a subscription to test this overwrite.");
        if (item.id.empty()) item.id = random_id();
        item.global = true;
        next.save_overwrite(std::move(item));
        w.core.compile(read_file(w.cache(next.active)), next);
    };
}

Client::Job Client::save_overwrite(Overwrite item) {
    return [item = std::move(item)](Worker& w) mutable {
        auto next = w.state.settings;
        if (item.id.empty()) item.id = random_id();
        next.save_overwrite(std::move(item));
        w.apply_overwrites(std::move(next));
    };
}

Client::Job Client::remove_overwrite(wstring id) {
    return [id](Worker& w) {
        auto next = w.state.settings;
        next.remove_overwrite(id);
        w.apply_overwrites(std::move(next));
    };
}

Client::Job Client::configure(Options options) {
    return [options = std::move(options)](Worker& w) {
        if (!options.executable.empty()) {
            auto path = native_path(options.executable);
            if (!path.is_absolute() || !is_executable(path)) throw runtime_error("Choose an existing core executable.");
        }
        auto const& current = w.state.settings.options;
        auto change = options.change_from(current);
        if (change == ConfigChange::mode && options.executable == current.executable)
            return set_mode(mode_index(options.mode))(w);
        auto next = w.state.settings;
        next.options = options;
        w.apply(std::move(next), change != ConfigChange::unchanged);
    };
}

Client::Job Client::preferences(Preferences value) {
    return [value = std::move(value)](Worker& w) {
        auto next = w.state.settings;
        if (next.preferences.bypass != value.bypass) bypass_patterns(value.bypass);
        next.preferences = value;
        w.apply(std::move(next), false);
    };
}
}
