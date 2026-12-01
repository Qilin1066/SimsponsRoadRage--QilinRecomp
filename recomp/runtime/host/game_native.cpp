// The game's functions the runtime replaces natively (game::kNative in
// recomp/src/game.hpp says why each can't be lifted), registered at their
// addresses in the supported build. One that isn't registered here stops
// the runtime, named, if anything calls it.
#include <cstdio>
#include <string>

#include "host.hpp"

namespace qilin::host {
namespace {

// 0x137BD0, VOID OutputDebugStringA(LPCSTR): XAPI hands the string to the
// kernel debugger (int 0x2D, BREAKPOINT_PRINT). The runtime prints it.
// (core: registered with the kNative entry.)
void output_debug_string_a(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    std::string text;
    for (uint32_t a = arg(c, 0); a && text.size() < 4096; ++a) {
        const char ch = char(rt::ld8(m, a, 0));
        if (!ch) break;
        text += ch;
    }
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    std::fprintf(stderr, "[guest] %s\n", text.c_str());
    ret(c, c.eax, 4);
}

// 0x1A5210, Bink's MMX probe (cdecl, no arguments; called once, from
// 0x19B175): toggles EFLAGS.ID to see whether cpuid exists, then returns
// cpuid's MMX bit (1 or 0). The Xbox's Pentium III has MMX: 1.
// (core: registered with the kNative entry.)
void bink_mmx_probe(rt::Context& c) { ret(c, 1, 0); }

// 0x0D3F10, Pure3D's debug break: int3; ret. Its debug hooks (0x1F8E5C:
// the print function 0xD3F00, which calls OutputDebugStringA, this, and
// an enabled byte) call it after a failed check, whose message has been
// printed. On a retail console there is no debugger to catch it: stop.
// (core: registered with the kNative entry.)
void debug_break(rt::Context&) { rt::trap(0x0D3F10, "Pure3D's debug break (int3) after a failed check: see the message before"); }

}  // namespace

void register_game_natives() {
    register_hle(0x0D3F10, "Pure3D's debug break", debug_break);
    register_hle(0x137BD0, "OutputDebugStringA", output_debug_string_a);
    register_hle(0x1A5210, "Bink's MMX probe", bink_mmx_probe);
}

}  // namespace qilin::host
