#pragma once
#include "linux.hpp"
#include <nlohmann/json_fwd.hpp>

namespace clashy {
class TunSession {
    Ref<GDBusConnection> bus;
    int monitor = -1;
    void call(const char* method);
public:
    ~TunSession();
    // The caller owns the returned descriptor and passes it only to the core.
    int prepare(nlohmann::json const& tun);
    void commit();
    void stop();
    bool healthy() const;
    int signal_fd() const { return monitor; }
};
}
