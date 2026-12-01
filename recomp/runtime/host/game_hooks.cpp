// Native code the lifted game runs before or after some of its own
// functions (game.hpp's conventions, before_entry and after_return): where an
// enhancement adjusts what the game's code passes or computed. None yet: each
// is added from a reading of this game's code (docs/code-analysis.md).
#include "host.hpp"

namespace qilin::rt {

void after_return(Context&, uint32_t fn) {
    trap(fn, "a function marked after_return that has no hook (host/game_hooks.cpp)");
}

void before_entry(Context&, uint32_t fn) {
    trap(fn, "a function marked before_entry that has no hook (host/game_hooks.cpp)");
}

}  // namespace qilin::rt
