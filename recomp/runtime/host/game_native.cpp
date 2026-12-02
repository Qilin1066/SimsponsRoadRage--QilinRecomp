// The game's functions the runtime replaces natively (game::kNative in
// recomp/src/game.hpp says why each can't be lifted), registered at their
// addresses in the supported build. One that isn't registered here stops
// the runtime, named, if anything calls it.
#include <cmath>
#include <cstdio>
#include <string>

#include "host.hpp"

namespace qilin::host {
namespace {

// 0x137BD0, VOID OutputDebugStringA(LPCSTR): XAPI hands the string to the
// kernel debugger (int 0x2D, BREAKPOINT_PRINT). The runtime prints it.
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

// 0x1A5210, Bink's MMX probe (cdecl, from 0x19B175): toggles EFLAGS' ID bit
// to see that cpuid exists, then answers cpuid's MMX bit (EDX bit 23) as 1
// or 0. The Xbox's Pentium III has MMX, so Bink takes its MMX paths, which
// are lifted like the rest.
void bink_has_mmx(rt::Context& c) { ret(c, 1, 0); }

// 0x0D3F10, Pure3D's debug break: int3; ret. Its debug hooks (0x1F8E5C:
// the print function 0xD3F00, which calls OutputDebugStringA, this, and
// an enabled byte) call it after a failed check, whose message has been
// printed. On a retail console there is no debugger to catch it: stop.
// (core: registered with the kNative entry.)
void debug_break(rt::Context&) { rt::trap(0x0D3F10, "Pure3D's debug break (int3) after a failed check: see the message before"); }

// 0x12B16A, the C runtime's _CIfmod: the dividend in ST(1), the divisor in
// ST(0), the remainder left in ST(0) with one pop. The original's fprem loop
// (0x12B174, reached through its dispatcher's table) leaves the exact
// remainder with the dividend's sign, which is fmod's, and rt::fprem
// computes it as the lifted fprem does. Its other entries, by the operands'
// classes, raise the C runtime's domain error (a zero divisor, an infinite
// dividend, a NaN): those stop. Called by the game at 0xC6277 and 0xC62A4
// (an angle or position wrapped into a period).
void ci_fmod(rt::Context& c) {
    const uint32_t i0 = c.ftop & 7u, i1 = (c.ftop + 1) & 7u;
    if (!(c.ftag & (1u << i0)) || !(c.ftag & (1u << i1))) rt::trap(0x12B16A, "_CIfmod with fewer than two x87 operands");
    const double x = c.st[i1], y = c.st[i0];
    if (!std::isfinite(x) || !std::isfinite(y) || y == 0.0)
        rt::trap(0x12B16A, "_CIfmod of an infinity, a NaN or by zero (the C runtime's domain error) isn't modelled yet");
    uint32_t sw = c.fpsw;
    c.st[i1] = rt::fprem(x, y, sw);
    c.ftag &= ~(1u << i0);  // the pop: ST(1) becomes ST(0)
    c.ftop = i1;
    ret(c, c.eax, 0);
}

}  // namespace

void register_game_natives() {
    register_hle(0x12B16A, "_CIfmod", ci_fmod);
    register_hle(0x0D3F10, "Pure3D's debug break", debug_break);
    register_hle(0x137BD0, "OutputDebugStringA", output_debug_string_a);
    register_hle(0x1A5210, "Bink's MMX probe", bink_has_mmx);
}

}  // namespace qilin::host
