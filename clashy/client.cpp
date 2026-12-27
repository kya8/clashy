#include "platform.hpp"
#include <deque>
#include <mutex>
#include <thread>
#include "configuration.hpp"
#include <future>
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

int64_t now() { return std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()); }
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
    bool force_quit{};

    std::mutex mutex;
    struct Work {
        Job action;
        Reply reply;
    };
    std::deque<Work> jobs;
    bool quitting{};
    std::stop_source cancellation;
    wstring requested_page;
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
                failure.shutdown = true;
                publish(std::move(failure));
            }
        });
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
        core.status(state, settings.options);
        core.groups(state);
        for (auto& group : state.groups) {
            auto const& selections = settings.current()->selections;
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

    void enable_proxy(wstring const& bypass) {
        if (!state.running) throw runtime_error("Start the Clash core before enabling the system proxy.");
        if (!state.proxy_error.empty()) throw runtime_error(utf8(state.proxy_error));
        if ((state.port && !core.owns_listener(state.port, state.host)) ||
            (state.socks && !core.owns_listener(state.socks, state.host)))
            throw runtime_error("Clash does not own the configured proxy listener. Check for port conflicts.");
        proxy.enable(state, bypass);
    }

    void stopped() {
        cancel_checks();
        core.stop();
        state.running = false;
        state.groups.clear();
        rules.reset();
        state.targets.clear();
        state.socks = 0;
        state.rule_count.reset();
        state.proxy_error.clear();
        state.version.clear();
        state.mode = -1;
        state.port = 0;
    }

    void transition(wstring text) {
        state.transition = std::move(text);
        Update update;
        announce(update);
        publish(std::move(update));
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
        if (state.settings.preferences.enable_proxy || proxy.active()) {
            try { enable_proxy(state.settings.preferences.bypass); }
            catch (...) { proxy.restore(); throw; }
        }
    }

    void apply(Settings next, bool reload) {
        std::string yaml;
        if (reload) {
            auto sub = next.current();
            auto source = sub ? read_file(cache(sub->id)) : "rules: ['MATCH,DIRECT']";
            yaml = core.compile(source, next);
        }
        auto previous_mode = state.mode;
        bool changed_proxy = false;
        bool live = state.running && reload;
        try {
            if (live) {
                cancel_checks();
                rules.reset();
                state.rule_count.reset();
                core.reload(yaml);
                connect(next);
                if (proxy.active()) {
                    enable_proxy(next.preferences.bypass);
                    changed_proxy = true;
                }
            }
            if (!live && proxy.active() && next.preferences.bypass != state.settings.preferences.bypass) {
                enable_proxy(next.preferences.bypass);
                changed_proxy = true;
            }
            write_settings(settings_file, next);
            state.settings = std::move(next);
            if (live) core.accept(std::move(yaml));
        } catch (...) {
            try {
                if (live) {
                    core.restore(previous_mode);
                    connect(state.settings);
                }
                if (changed_proxy) enable_proxy(state.settings.preferences.bypass);
            } catch (...) {
                proxy.restore();
                stopped();
                throw runtime_error("Could not restore the running configuration. Clash was stopped.");
            }
            throw;
        }
    }

    void apply_overwrites(Settings next) {
        bool changed = !state.settings.same_overwrites(next);
        apply(std::move(next), changed);
    }

    void install(Subscription sub, std::string text) {
        auto id = sub.id;
        Settings next = state.settings;
        bool active = next.active == id;
        if (!active) validate_yaml(text);
        sub.updated = now();
        sub.id = random_id();
        if (active) next.active = sub.id;
        auto file = cache(sub.id);
        auto name = sub.name;
        if (id.empty()) next.subscriptions.push_back(std::move(sub));
        else find(next, id) = std::move(sub);
        // Publish the new cache revision only after a successful apply.
        write_file(file, text);
        try { apply(std::move(next), active); }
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
            if (auto it = state.targets.find(check.name); it != state.targets.end()) {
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
            downloads.push_back({id, background([source = it->source, direct = state.settings.preferences.direct_fetch] {
                return fetch(source, direct);
            })});
        }
        if (downloads.empty() && refreshes.empty()) {
            if (!refresh_errors.empty()) {
                update.error = L"Subscription refresh failed\n" + refresh_errors;
                refresh_errors.clear();
                update.notice = Update::Notice::refresh;
            }
            changed |= state.refreshing;
            state.refreshing = false;
        }
        if (changed) announce(update);
    }

    void view(Update& update, wstring const& page, RuleQuery const& query) {
        if (page == L"Logs") update.log = core.logs();
        if (!state.running) return;
        if (page == L"Home" || page == L"Connections") update.traffic = core.connections(page == L"Connections");
        if (page == L"Rules") {
            if (!rules) rules.emplace(core.rules());
            update.rules = rules->page(query);
            if (state.rule_count != update.rules->total) {
                state.rule_count = update.rules->total;
                announce(update);
            }
        }
        if (page == L"Proxies" && core.groups(state)) announce(update);
    }

    void run(Launch launch) {
        Update initial;
        if (!events.primary(launch)) {
            initial.shutdown = true;
            publish(std::move(initial));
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
            wstring page;
            bool quit, force, reload;
            RuleQuery query;
            {
                std::scoped_lock lock(mutex);
                quit = quitting;
                force = force_quit;
                page = requested_page;
                query = requested_rules;
                reload = std::exchange(reload_rules, false);
                update.generation = generation;
                if (!quit && !jobs.empty()) {
                    work = std::move(jobs.front());
                    jobs.pop_front();
                }
            }
            if (reload || page != L"Rules") rules.reset();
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
                        events.reset();
                        publish(std::move(update));
                        events.pause();
                        continue;
                    }
                }
                stopped();
                update.shutdown = true;
                publish(std::move(update));
                return;
            }

            if (state.running && events.exited()) {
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
                if (work.action) {
                    std::scoped_lock lock(mutex);
                    jobs.push_front(std::move(work));
                }
                continue;
            }

            if (page != L"Proxies" && (!state.targets.empty() || !state.testing.empty())) {
                cancel_checks();
                state.targets.clear();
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
            int64_t due = INT64_MAX;
            Subscription const* pending{};
            for (auto const& sub : state.settings.subscriptions) {
                if (sub.hours <= 0 || !downloads.empty()) continue;
                auto last = sub.updated;
                if (auto it = state.failures.find(sub.id); it != state.failures.end()) last = std::max(last, it->second.time);
                auto when = last + 3600LL * sub.hours;
                if (when < due) { due = when; pending = &sub; }
            }
            if (!work.action && pending && due <= now()) {
                refreshes.push_back(pending->id);
                continue;
            }
            if (work.action) {
                update.completed = true;
                try {
                    work.action(*this);
                } catch (...) {
                    update.error = error_text();
                    core.record(update.error);
                }
                if (work.reply) work.reply(std::exchange(update.error, {}));
                announce(update);
                publish(std::move(update));
                next = clock::now();
                continue;
            }

            // No UI polling or connection snapshot is retained by a hidden window.
            if (seen != update.generation || next <= clock::now()) {
                seen = update.generation;
                try { view(update, page, query); }
                catch (...) { update.error = error_text(); }
                if (update.log || update.traffic || update.rules || update.state || !update.error.empty())
                    publish(std::move(update));
                next = clock::time_point::max();
                if (page == L"Logs" || (state.running && (page == L"Home" || page == L"Connections")))
                    next = clock::now() + 2s;
                if (state.running && page == L"Proxies") next = clock::now() + 5s;
                continue;
            }
            auto timeout = next == clock::time_point::max() ? -1ms :
                std::max(1ms, std::chrono::duration_cast<std::chrono::milliseconds>(next - clock::now()));
            if (pending) {
                auto delay = std::chrono::seconds{std::clamp<int64_t>(due - now(), 1, 3600)};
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
    std::scoped_lock lock(worker->mutex);
    worker->jobs.push_back({std::move(action), std::move(reply)});
    worker->events.notify();
}

uint64_t Client::observe(wstring page, RuleQuery query, bool reload) {
    std::scoped_lock lock(worker->mutex);
    worker->requested_page = std::move(page);
    worker->requested_rules = std::move(query);
    worker->reload_rules |= reload;
    worker->events.notify();
    return ++worker->generation;
}

void Client::resume() {
    std::scoped_lock lock(worker->mutex);
    worker->quitting = false;
    worker->cancellation = {};
    worker->events.notify();
}

void Client::shutdown(bool force) {
    std::scoped_lock lock(worker->mutex);
    worker->quitting = true;
    worker->cancellation.request_stop();
    worker->force_quit = force;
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
        auto it = std::ranges::find(w.state.groups, group, &Group::name);
        if (it == w.state.groups.end()) return;
        for (auto const& name : names) {
            auto target = w.state.targets.find(name);
            if (target == w.state.targets.end() || !target->second.endpoint ||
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

Client::Job Client::set_mode(int index) {
    return [index](Worker& w) {
        auto next = w.state.settings;
        next.options.mode = index;
        auto previous = w.state.mode;
        if (!w.state.running) return w.apply(std::move(next), true);
        try {
            w.core.mode(index);
            w.core.status(w.state, next.options);
            if (w.state.mode != index) throw runtime_error("Clash did not apply the routing mode.");
            w.apply(std::move(next), false);
        } catch (...) {
            w.core.mode(previous);
            w.state.mode = previous;
            throw;
        }
        w.core.record(L"Routing mode changed to " + wstring(modes.at(index)));
    };
}

Client::Job Client::select(wstring group, wstring target) {
    return [group = std::move(group), target = std::move(target)](Worker& w) {
        auto item = std::ranges::find(w.state.groups, group, &Group::name);
        if (item == w.state.groups.end() || !item->manual() ||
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

Client::Job Client::save_subscription(wstring id, wstring name, wstring source, int hours, Assignments assigned) {
    auto trim = [](wstring& text) {
        text.erase(0, text.find_first_not_of(L" \t\r\n"));
        text.erase(text.find_last_not_of(L" \t\r\n") + 1);
    };
    trim(name);
    trim(source);
    return [=](Worker& w) {
        if (name.empty() || source.empty()) throw runtime_error("Enter a name and a subscription source.");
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
        next.subscriptions.push_back(copy);
        auto destination = w.cache(copy.id);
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
        bool active = id == next.active;
        std::erase_if(next.subscriptions, [&](auto const& sub) { return sub.id == id; });
        if (active && next.subscriptions.empty()) {
            w.proxy.restore();
            w.stopped();
            next.resume = false;
            next.active.clear();
        } else if (active) next.active = next.subscriptions.front().id;
        auto reload = active && !next.active.empty();
        w.apply(std::move(next), reload);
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
        if (!options.executable.empty() && (!native_path(options.executable).is_absolute() ||
            !is_executable(native_path(options.executable)))) throw runtime_error("Choose an existing core executable.");
        auto next = w.state.settings;
        next.options.executable = options.executable;
        if (next.options == options) return w.apply(std::move(next), false);
        next.options.mode = options.mode;
        if (options.mode >= 0 && next.options == options && options.executable == w.state.settings.options.executable)
            return set_mode(options.mode)(w);
        next.options = options;
        w.apply(std::move(next), true);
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
