// The game's functions the runtime replaces natively (game::kNative in
// recomp/src/game.hpp says why each can't be lifted), registered at their
// addresses in the supported build. One that isn't registered here stops
// the runtime, named, if anything calls it.
#include <cstdio>
#include <string>

#include "host.hpp"
#include "crash_tag_team_racing_build.hpp"
#include "xapi_startup.hpp"

namespace qilin::host {
namespace {

// VOID OutputDebugStringA(LPCSTR): XAPI hands the string to the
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

void crash_bink_probe(rt::Context& c) {
    using namespace crash_tag_team_racing;
    const rt::Mem m{c.mem, c.mem_size};
    uint32_t has_mmx = rt::ld32(m, kBinkHasMmx, 0);
    if (has_mmx & 0x80000000u) {
        has_mmx = 1;  // the guest Pentium III supports MMX
        rt::st32(m, kBinkHasMmx, has_mmx, 0);
    }
    rt::st32(m, kBinkUseMmx, has_mmx != 0 && !(arg(c, 0) & 0x40000u), 0);
    ret(c, has_mmx, 0);
}

void crash_patch_kernel(rt::Context& c) {
    xapi_flat_startup<0x370BE0>(c);
}

void crash_change_descriptor(rt::Context&) {
    rt::trap(crash_tag_team_racing::kChangeKernelDescriptor, "Crash Tag Team Racing: Xbox kernel descriptor change is unsupported");
}

// 0x0D3F10, Pure3D's debug break: int3; ret. Its debug hooks (0x1F8E5C:
// the print function 0xD3F00, which calls OutputDebugStringA, this, and
// an enabled byte) call it after a failed check, whose message has been
// printed. On a retail console there is no debugger to catch it: stop.
// (core: registered with the kNative entry.)
void debug_break(rt::Context&) { rt::trap(0x0D3F10, "Pure3D's debug break (int3) after a failed check: see the message before"); }

}  // namespace

void register_debug_output(uint32_t address) { register_hle(address, "OutputDebugStringA", output_debug_string_a); }

void register_crash_tag_team_racing_natives() {
    using namespace crash_tag_team_racing;
    register_debug_output(kOutputDebugString);
    register_hle(kBinkMmxProbe, "Bink MMX probe", crash_bink_probe);
    register_hle(kPatchKernelCode, "Xbox kernel code patch", crash_patch_kernel);
    register_hle(kChangeKernelDescriptor, "Xbox kernel descriptor change", crash_change_descriptor);
}

void register_game_natives() {
    register_hle(0x0D3F10, "Pure3D's debug break", debug_break);
    register_debug_output(0x137BD0);
    register_hle(0x1A5210, "Bink's MMX probe", bink_has_mmx);
}

}  // namespace qilin::host
