#pragma once

#include <clashy/model.hpp>

namespace clashy {

inline constexpr auto rule_page_capacity = RulePageInfo::capacity;

inline bool search_rules(RuleIndex& index, [[clang::noescape]] bool (^ _Nonnull match)(size_t),
                         [[clang::noescape]] bool (^ _Nonnull cancelled)()) {
    return index.search(match, cancelled);
}

// Import as inout so Swift borrows the index without copying its matches.
inline RulePageInfo rule_page(RuleIndex& index, size_t page,
                              [[clang::noescape]] void (^ _Nonnull visit)(size_t)) {
    return index.page(page, visit);
}

} // namespace clashy
