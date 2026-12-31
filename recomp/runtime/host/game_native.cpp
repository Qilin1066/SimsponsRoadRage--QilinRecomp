// The game's functions the runtime replaces natively (game::kNative in
// recomp/src/game.hpp says why each can't be lifted), registered at their
// addresses in the supported build. One that isn't registered here stops
// the runtime, named, if anything calls it.
#include <cstdio>
#include <string>

#include "host.hpp"
#include "crash_tag_team_racing_build.hpp"
#include "dark_summit_build.hpp"
#include "hit_and_run_build.hpp"
#include "hit_and_run_usa_build.hpp"
#include "road_rage_e3_build.hpp"
#include "scarface_build.hpp"
#include "xapi_startup.hpp"
#include "log.hpp"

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
    qilin::log_error("[guest] %s\n", text.c_str());
    note_guest_message(text);
    ret(c, c.eax, 4);
}

// 0x1A5210, Bink's MMX probe (cdecl, from 0x19B175): toggles EFLAGS' ID bit
// to see that cpuid exists, then answers cpuid's MMX bit (EDX bit 23) as 1
// or 0. The Xbox's Pentium III has MMX, so Bink takes its MMX paths, which
// are lifted like the rest.
void bink_has_mmx(rt::Context& c) { ret(c, 1, 0); }

template <uint32_t HasMmx, uint32_t UseMmx>
void cached_bink_probe(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    uint32_t has_mmx = rt::ld32(m, HasMmx, 0);
    if (has_mmx & 0x80000000u) {
        has_mmx = 1;  // the guest Pentium III supports MMX
        rt::st32(m, HasMmx, has_mmx, 0);
    }
    rt::st32(m, UseMmx, has_mmx != 0 && !(arg(c, 0) & 0x40000u), 0);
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
void debug_break_e3(rt::Context&) { rt::trap(road_rage_e3::kDebugBreak, "Pure3D's debug break (int3) after a failed check: see the message before"); }

// The alpha kit's network library (XNET), which only Radical's debugger link
// calls: as it starts, the demo opens a socket its programmers' tools would
// connect to, and looks for one connecting ten times a second. There is no
// network here: the library starts, no socket opens and nobody connects.
template <uint32_t ArgBytes>
void no_network(rt::Context& c) { ret(c, 0xFFFFFFFFu, ArgBytes); }  // SOCKET_ERROR, INVALID_SOCKET
template <uint32_t ArgBytes>
void network_started(rt::Context& c) { ret(c, 0, ArgBytes); }

}  // namespace

void register_debug_output(uint32_t address) { register_hle(address, "OutputDebugStringA", output_debug_string_a); }

void register_road_rage_e3_natives() {
    using namespace road_rage_e3;
    register_debug_output(kOutputDebugString);
    register_hle(kDebugBreak, "Pure3D's debug break", debug_break_e3);
    register_hle(0x50CE21, "XNetStartup", network_started<8>);
    register_hle(0x50CBFF, "WSAStartup", network_started<8>);
    register_hle(0x50CCFE, "WSACleanup", network_started<0>);
    register_hle(0x50CDE6, "XNetCleanup", network_started<0>);
    register_hle(0x50D007, "socket", no_network<12>);
    register_hle(0x50D0B2, "closesocket", no_network<4>);
    register_hle(0x50D213, "setsockopt", no_network<20>);
    register_hle(0x50D53F, "ioctlsocket", no_network<12>);
    register_hle(0x50D623, "bind", no_network<12>);
    register_hle(0x50D6C8, "connect", no_network<12>);
    register_hle(0x50D7B6, "listen", no_network<8>);
    register_hle(0x50D85D, "accept", no_network<12>);
    register_hle(0x50DB49, "recv", no_network<16>);
    register_hle(0x50DCF2, "send", no_network<16>);
}

void register_dark_summit_natives() {
    register_debug_output(dark_summit::kOutputDebugString);
    register_hle(dark_summit::kBinkMmxProbe, "Bink's MMX probe", bink_has_mmx);
}

void register_crash_tag_team_racing_natives() {
    using namespace crash_tag_team_racing;
    register_debug_output(kOutputDebugString);
    register_hle(kBinkMmxProbe, "Bink MMX probe", cached_bink_probe<kBinkHasMmx, kBinkUseMmx>);
    register_hle(kPatchKernelCode, "Xbox kernel code patch", crash_patch_kernel);
    register_hle(kChangeKernelDescriptor, "Xbox kernel descriptor change", crash_change_descriptor);
}

void register_hit_and_run_bink() {
    using namespace hit_and_run;
    register_hle(kBinkMmxProbe, "Bink MMX probe", cached_bink_probe<kBinkHasMmx, kBinkUseMmx>);
}

void register_hit_and_run_usa_bink() {
    using namespace hit_and_run_usa;
    register_hle(kBinkMmxProbe, "Bink MMX probe", cached_bink_probe<kBinkHasMmx, kBinkUseMmx>);
}

void register_scarface_bink() {
    using namespace scarface;
    register_hle(kBinkMmxProbe, "Bink MMX probe", cached_bink_probe<kBinkHasMmx, kBinkUseMmx>);
}

void register_game_natives() {
    register_hle(build_address("Pure3D debug break"), "Pure3D's debug break", debug_break);
    register_debug_output(build_address("OutputDebugStringA"));
    register_hle(build_address("Bink MMX probe"), "Bink's MMX probe", bink_has_mmx);
}

}  // namespace qilin::host
