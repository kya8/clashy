#pragma once
#include "Storage.hpp"

namespace clashy {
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
}
