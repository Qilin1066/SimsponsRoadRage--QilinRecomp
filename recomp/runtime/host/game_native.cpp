// The game's functions the runtime replaces natively (game::kNative in
// recomp/src/game.hpp says why each can't be lifted), registered at their
// addresses in the supported build. One that isn't registered here stops
// the runtime, named, if anything calls it.
#include "host.hpp"

namespace qilin::host {

void register_game_natives() {}

}  // namespace qilin::host
