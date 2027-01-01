// The runtime's host side: guest memory layout, the registry of native
// replacements for code that isn't lifted (kernel, XAPI, CRT, D3D and the
// other XDK libraries: HLE), and helpers for writing them.
//
// Lifted code reaches unlifted code through rt::call_unlifted: direct calls
// to a stub, indirect calls the function table doesn't know, and kernel
// imports, whose thunk slots hold 0x80000000 | ordinal. call_unlifted runs the
// registered replacement; there's no fallback, so anything not registered
// stops the game with a report naming it and its caller.
#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "guest.hpp"

namespace qilin::platform {
class Window;
class Input;
struct PadState;
class AudioOut;
struct Settings;
}

namespace qilin::host {

// ---- Guest memory: RAM flat from address 0. 64 MB is the retail Xbox's;
// qilin_run --ram-mb raises it (the game reads the size from
// GlobalMemoryStatus and works with more). The top 128 KB holds the kernel's
// data-export objects and the main thread's KPCR and KTHREAD; the main
// stack sits below that, and the rest above the image is the guest's to
// allocate.
inline constexpr uint32_t kRetailRamMb = 64;
inline constexpr uint32_t kMaxRamMb = 1024;  // guest pointers stay below 0x80000000, where the kernel's addresses start
struct MemoryMap {
    uint32_t ram_size;
    uint32_t kernel_data() const { return ram_size - 0x10000; }  // objects behind the kernel's data exports, 256 bytes each
    uint32_t kpcr() const { return ram_size - 0x20000; }          // the main thread's processor control region (fs)
    uint32_t kthread() const { return kpcr() + 0x1000; }
    uint32_t stack_top() const { return kpcr(); }                // the main thread's stack grows down from here
    static constexpr uint32_t kStackSize = 1u << 20;
    uint32_t stack_bottom() const { return stack_top() - kStackSize; }
};
const MemoryMap& memory_map();
void set_memory_map(MemoryMap m);
inline constexpr uint32_t kReturnSentinel = 0xFFFFFFF0u;  // return address of the outermost call

// ---- Kernel exports (third_party/nxdk/xboxkrnl.exe.def).
struct KernelExport {
    uint16_t ordinal;
    const char* name;
    uint16_t arg_bytes;  // stdcall: what the callee pops
    bool data;           // a variable, not a function: its thunk slot gets the variable's address
    bool fastcall;
};
const KernelExport* kernel_export(uint32_t ordinal);  // nullptr if unknown
const KernelExport* kernel_export(std::string_view name);
inline constexpr uint32_t kernel_addr(uint32_t ordinal) { return 0x80000000u | ordinal; }

// ---- Replacements.
using HleFn = void (*)(rt::Context&);
void register_hle(uint32_t guest_addr, const char* name, HleFn fn);
size_t hle_count();

// stdcall: argument i (from 0) is at [esp + 4 + 4i]; returning pops the
// return address into ret_to and the callee's arguments, as `ret n` does.
uint32_t arg(const rt::Context& c, int i);
// Calls a lifted guest function (cdecl) from the runtime, e.g. a callback the
// game registered; esp is restored afterwards.
void call_guest(rt::Context& c, uint32_t fn, std::initializer_list<uint32_t> args);
void ret(rt::Context& c, uint32_t eax, uint32_t arg_bytes);

// ---- Guest virtual memory (the kernel's Nt*VirtualMemory and Mm*
// contiguous allocations) over the RAM between the end of the image and the
// main stack. As on the Xbox: 4 KB pages, reservations on 64 KB boundaries,
// pages committed inside a reservation, committed pages zeroed. The address
// space is flat (guest address = RAM offset), so a reservation is backed by
// RAM from the start; "committed" is bookkeeping, which the statistics and
// NtQueryVirtualMemory report.
class VirtualMemory {
public:
    static constexpr uint32_t kPage = 0x1000, kGranularity = 0x10000;
    static constexpr uint32_t kMemCommit = 0x1000, kMemReserve = 0x2000, kMemFree = 0x10000, kMemPrivate = 0x20000;
    struct Info {
        uint32_t base, allocation_base, allocation_protect, size, state, protect, type;
    };
    // lo, hi: 64 KB aligned. host_backed: the range is the guest's virtual
    // memory, whose host pages are made accessible on commit and given
    // back on decommit and release (commit_guest_pages, free_guest_pages).
    void init(uint8_t* ram, uint32_t lo, uint32_t hi, bool host_backed = false);
    // Reserves `size` bytes (rounded up to pages) at `base` (rounded down to
    // 64 KB, the reservation still covering every page of base..base+size),
    // or anywhere free if base is 0, lowest first or highest first, at
    // `align`. Returns the base, or 0 if that range isn't free (nothing is
    // changed then; a size of 0 or an alignment not a power of two is refused).
    // lowest/highest bound the whole reservation (contiguous allocations' limits).
    uint32_t reserve(uint32_t base, uint32_t size, uint32_t protect, bool top_down, uint32_t align = kGranularity,
                     uint32_t lowest = 0, uint32_t highest = 0xFFFFFFFFu);
    // Commits pages of one reservation, zeroing those not already committed.
    bool commit(uint32_t base, uint32_t size, uint32_t protect);
    bool decommit(uint32_t base, uint32_t size);
    bool release(uint32_t base);                         // a whole reservation, by its base
    std::optional<Info> query(uint32_t addr) const;      // nullopt outside the managed range
    uint32_t region_size(uint32_t base) const;           // a reservation's size, 0 if base isn't one
    uint32_t lo() const { return lo_; }
    uint32_t hi() const { return hi_; }
    uint64_t committed_bytes() const { return committed_; }
    uint64_t uncommitted_bytes(uint32_t base, uint32_t size) const;  // in [base, base + size), of one reservation
    uint64_t reserved_bytes() const { return reserved_; }

private:
    struct Region {
        uint32_t size, protect;
        std::vector<uint32_t> page_protect;  // 0: reserved only
    };
    uint8_t* ram_ = nullptr;
    uint32_t lo_ = 0, hi_ = 0;
    bool host_backed_ = false;
    std::map<uint32_t, Region> regions_;
    // Where reservations are, those that touch joined: start to end. A load
    // makes thousands, most side by side, and every one looks for its gap.
    std::map<uint32_t, uint32_t> used_;
    uint64_t reserved_ = 0, committed_ = 0;  // bytes
    const std::pair<const uint32_t, Region>* find(uint32_t addr) const;
};
// RAM: what the image, the main stack and the kernel leave, for the
// title's contiguous memory (reservations here are physical pages).
VirtualMemory& vm();
// The title's virtual memory, above RAM (NtAllocateVirtualMemory): its
// address space costs nothing, its committed pages come out of RAM.
VirtualMemory& virtual_memory();
// Whether `bytes` more of RAM can be used: the RAM range's size, less its
// reservations and the virtual memory's committed pages.
bool physical_room(uint64_t bytes);
// Says on the console that a guest allocation found no room (what, its size).
void out_of_memory(const char* what, uint32_t bytes);

// What follows down to register_xinput is declared for the libraries that
// arrive after the analysis (they are registered at addresses in the game's
// XBE); kernel.cpp already holds the console settings among them.
// XAPI replacements, registered by address.
void register_xapi();
// Natively replaced game functions with latent bugs (game_fixes.cpp).
void register_game_fixes();
// Direct3D (d3d.cpp), over the Vulkan renderer.
struct D3dConfig {
    std::string dump_dir;     // write each presented frame there as frame_NNNNN.png (--dump-frames)
    uint64_t max_frames = 0;  // stop after this many frames, 0 for never (--frames)
    uint64_t dump_every = 1;  // with dump_dir, only every this many frames (--dump-every)
    int gpu = -1;             // Vulkan device index, -1 for the best one (--gpu)
    std::string pipeline_cache;  // the renderer's compiled pipelines between runs, in the data directory
    struct ShaderWarmup {
        std::filesystem::path stamp;
        std::chrono::steady_clock::time_point deadline;
    };
    std::optional<ShaderWarmup> shader_warmup;
    platform::Window* window = nullptr;  // where frames are shown; none with --headless
    platform::Input* input = nullptr;    // controllers, whose events the window's pump passes on
    platform::Settings* settings = nullptr;  // roadrage.ini (the settings menu changes and saves it)
    std::string first_notice;  // shown once over the game's first picture
    std::string settings_folder;             // where it's kept
    std::string game_title = "The Simpsons: Road Rage";
    // Games which cache the console's display mode at boot keep that picture
    // aspect until restart. Zero uses Road Rage's live camera widening.
    float boot_aspect = 0;
    float native_aspect = 0;  // the guest console mode beneath a wider host view
};
void register_d3d(const D3dConfig& config);
void register_road_rage_e3_d3d(const D3dConfig& config);
void register_dark_summit_d3d(const D3dConfig& config);
void register_crash_tag_team_racing_d3d(const D3dConfig& config);
void register_hit_and_run_d3d(const D3dConfig& config);
void register_hit_and_run_usa_d3d(const D3dConfig& config);
void register_scarface_d3d(const D3dConfig& config);
const D3dConfig& d3d_config();
// The Direct3D device destroyed (the menu, then the renderer: its worker
// threads joined, the GPU idle, the pipeline cache saved, the surface gone
// before the window), queued frames written and an unfinished F9 capture
// closed. Safe to call again, and before any device.
void shutdown_d3d();
// The player's orderly end, on every way a run stops (the game leaving
// through HalReturnToFirmware, the window or the menu's Quit, --frames, a
// renderer that can't start) before std::exit: the controllers' motors
// stopped, the mixer joined and a --dump-audio file finished
// (shutdown_dsound), then shutdown_d3d; the window, controllers and sound
// device go after it, at exit. Safe to call again.
void shutdown_player();
// What a stop with an error (rt::trap) still does for the player, which
// can't wait for that orderly end as other guest threads may be blocked:
// the controllers' motors stopped (run.cpp), which some keep running for as
// long as they have power. With the action set, the files the game wrote are
// finished and the reason is shown too (stop_notice.hpp, show_stop_reason),
// also when the renderer ends the run over a failed driver.
void at_stop(void (*action)());
// The reason a run stopped, in a message box, waiting for its OK: on
// Windows, where the game was started without the launcher and nobody sees
// stderr (stderr_seen); nothing elsewhere (crash.cpp).
void show_stop_reason(const char* why);
// A crash or another stop in the middle of a game leaves its report (what the
// log says of it) in `folder`, from now on; not before, and not on Android and
// iOS, whose apps tell of it themselves. The next start takes it: the name of
// the report, its own file until the next one, or empty.
void keep_crash_report(const std::filesystem::path& folder);
std::string take_crash_report(const std::filesystem::path& folder);
// Whether what's written to stderr can be read after the run: it goes to a
// file or a pipe (the launcher's), or to a console the game shares with the
// shell it was typed in. A console of the game's own closes with it.
bool stderr_seen();

// The console's audio setting the game reads (ExQueryNonVolatileSetting):
// surround with Dolby Digital when the output is 5.1, else stereo.
void set_audio_surround(bool surround);
bool audio_surround();
// The console's language the game reads (XC_LANGUAGE: 1 English, 3 German,
// 4 French, 5 Spanish, 6 Italian).
void set_console_language(uint32_t language);
uint32_t console_language();
// The console's widescreen setting (16:9) the game reads.
void set_console_widescreen(bool widescreen);
// The shape the game draws for (aspect.cpp): 4:3 is the console's 4:3
// setting; anything wider widens the game's 16:9 cameras to it (the same
// vertical view, more at the sides), up to kMaxGameAspect. Before the game
// starts (running false) it sets what the game will read; while it runs
// (from its own thread, between frames) it switches the game over.
constexpr float kMaxGameAspect = 4.0f;
float game_aspect_ratio(float requested);  // what set_game_aspect makes of it: 0 → 16:9, clamped to 4:3–4
void set_game_aspect(const rt::Mem& m, float aspect, bool running);
void road_rage_select_e3();  // the E3 2001 demo's cameras instead of the release's
// Before the cameras' SetFOV (game_hooks.cpp): widens its field of view.
void projection_built(rt::Context& c);
// H&R's Pure3D camera setter computes projection and culling together.
void hit_and_run_select_release(bool usa);  // whose world layer the view hooks below look for: the USA/Japan release's, or PAL's
void hit_and_run_projection_built(rt::Context& c);
void hit_and_run_projection_finished(rt::Context& c);
void hit_and_run_camera_apply(rt::Context& c);
void hit_and_run_camera_applied(rt::Context& c);
bool hit_and_run_camera_projection(float horizontal_cotangent, float aspect);
float hit_and_run_shape_widened(float aspect);
// After Road Rage's look-up of today's holiday costume (game_hooks.cpp): the
// settings' choice in its result's place.
void holiday_costume_found(rt::Context& c);
// Road Rage's cheats, hidden car and films as the settings have them, put
// where the game keeps them; each time it asks the time (game_hooks.cpp).
void road_rage_extras(rt::Context& c);
bool is_road_rage_distance_hook(uint32_t address);
// How wide a race's cameras see, in percent of the game's own; whether that is a change (then rewiden_cameras).
bool set_field_of_view(uint32_t percent);
void road_rage_distance_begin(rt::Context& c);
void road_rage_distance_end(rt::Context& c);
void hit_and_run_view_begin(rt::Context& c);
void hit_and_run_view_end(rt::Context& c);
void hit_and_run_visibility_begin(rt::Context& c);
void hit_and_run_visibility_end(rt::Context& c);
// The game's cameras set again for a new shape (aspect.cpp).
void rewiden_cameras(rt::Context& c);
// Whether a camera was given this aspect (aspect.cpp): a projection built
// with it is a camera's view, not 2D laid out for the screen.
bool camera_aspect(float aspect);
// The volume of what's played (0 to 1), and pausing the sound with the game
// (the settings menu): nothing is mixed and the audio clock stands still.
void set_output_volume(float volume);
// Both sides the same, and the left (-1) or the right (1) louder than the other.
void set_output_sides(bool mono, float balance);
// Quiet sounds up and loud ones down (audio/night_mode.hpp).
void set_night_mode(bool on);
void pause_audio(bool paused);
// The sound settings changed while the game runs: the output opened again on
// the device named (empty: the system's default), or with 2 or 6 channels
// (0: the device's own). Nothing without sound output.
void set_audio_device(const std::string& device);
void set_audio_channels(uint32_t channels);

// DirectSound (dsound.cpp), over the software mixer; dump_wav non-empty
// writes everything mixed there (--dump-audio).
void shutdown_dsound();
void register_dsound(const std::string& dump_wav, platform::AudioOut* out);
void register_road_rage_e3_dsound(const std::string& dump_wav, platform::AudioOut* out);
void register_dark_summit_dsound(const std::string& dump_wav, platform::AudioOut* out);
void register_hit_and_run_dsound(const std::string& dump_wav, platform::AudioOut* out);
void register_hit_and_run_usa_dsound(const std::string& dump_wav, platform::AudioOut* out);
void register_crash_dsound(const std::string& dump_wav, platform::AudioOut* out);
void register_scarface_dsound(const std::string& dump_wav, platform::AudioOut* out);
// Brings the mix up to now (DirectSound calls do this too); Swap calls it, so
// sound keeps playing while the game doesn't reach DirectSound.
void pump_audio(rt::Context& c);
// The host's housekeeping while the game waits without swapping (its busy
// loops read QueryPerformanceCounter), at most every 16 ms: what each
// library added (D3D the window's events, DirectSound the mix).
void idle(rt::Context& c);
// The Xbox's time-stamp counter (rdtsc, 733 MHz), from the host's clock: what
// XAPI's QueryPerformanceCounter reads.
uint64_t tsc_now(std::chrono::nanoseconds work = {});
// The game's clock stands still while the settings menu is open: the
// time-stamp counter and KeTickCount (GetTickCount, by which this game times
// its frames) leave out the time from game_clock_pause(true) to (false), so
// neither the game's frame timer nor anything else reading them sees a jump.
void game_clock_pause(bool on);
bool game_clock_paused();  // between the two
uint64_t times_slept();    // how often the computer has slept in the middle of the game
// The scheduler's clock is running, at `now`: called every millisecond or
// so. A gap of seconds is the PC's sleep, left out as a pause is.
// `boot_ahead` (boot_clock_ahead) tells a sleep the steady clock doesn't show.
void game_clock_beat(std::chrono::steady_clock::time_point now, std::chrono::nanoseconds boot_ahead = {});
// How far the clock that goes on while the computer sleeps is ahead of the
// steady one, on Linux and Android, whose steady clock stands still; elsewhere 0.
std::chrono::nanoseconds boot_clock_ahead();
// The time the game's clock has stood still up to `now` (a pause under way included).
std::chrono::nanoseconds game_clock_stopped(std::chrono::steady_clock::time_point now);
void add_idle_hook(void (*hook)(rt::Context&));

// This game's natively replaced functions (game_native.cpp), for the supported build only.
void register_game_natives();
void register_debug_output(uint32_t address);
void register_road_rage_e3_natives();
void register_dark_summit_natives();
void register_hit_and_run_bink();
void register_hit_and_run_usa_bink();
void register_scarface_bink();
void register_crash_tag_team_racing_natives();
// A file the game may ask for that the disc doesn't have, and the one in
// the same folder that stands in for it (kernel_io.cpp).
void add_disc_fallback(const std::string& missing, const std::string& stand_in);

// XInput (xinput.cpp): the controller ports, over `input` (null: nothing plugged in).
void register_xinput(platform::Input* input);
void register_crash_tag_team_racing_xinput(platform::Input* input);
void register_road_rage_e3_xinput(platform::Input* input);
void register_dark_summit_xinput(platform::Input* input);
void register_hit_and_run_xinput(platform::Input* input);
void register_hit_and_run_usa_xinput(platform::Input* input);
void register_scarface_xinput(platform::Input* input);

// Scripted controller presses (qilin_run --press), on port 1 over whatever
// a real controller there does: comma-separated FRAME:BUTTONS[/FRAMES],
// BUTTONS one or more of a b x y black white lt rt up down left right
// start back ls rs, or a thumbstick pushed fully (lu ld ll lr, ru rd rl
// rr), joined by +, held from frame FRAME (counted as frames
// are shown) for FRAMES (default 6). False, with why, if it doesn't parse.
// Prefix the whole script with "ms:" for elapsed milliseconds instead
// of frames, starting at the port's first poll (default hold: 100 ms).
bool set_input_script(std::string_view script, std::string* why, uint32_t port = 0);
// Port `port`'s state with the script's presses for the frame now shown
// added, and the ports the script plugs in (bit n: port n).
platform::PadState with_script(uint32_t port, platform::PadState s);
uint32_t scripted_ports();
uint64_t scripted_connection_id(uint32_t port);
// Frames shown so far (Swap or an overlay update), for the script; the
// Direct3D layer counts each with frame_shown().
uint64_t frames_shown();
void frame_shown();
// The calling thread's CPU time in ms (its work, not its waits).
double thread_cpu_ms();
// The kernel replacements, registered at kernel_addr(ordinal) (kernel.cpp).
void register_kernel();
// The build's line (build_line.hpp: "<title> QilinRecomp <version> (<system>
// <processor>)") made and written to stdout and stderr (the launcher's
// run.log and run-errors.log; iPadOS: stdout only, the one log.txt): first,
// before anything else is logged (crash.cpp). Only the first call does it.
void announce_build(const char* title);
// A crash in native code, or an exception nobody caught, said on stderr
// before the program ends as it would have (crash.cpp): once, at the start,
// before guest RAM is mapped (its fault handler passes faults outside guest
// memory on to the one before it). The build's line comes before it.
void report_crashes();
// Room on the calling thread's stack for that line after a stack overflow
// (Windows; nothing elsewhere). Every guest thread's host thread calls it.
void guard_thread_stack();
void register_kernel_crypto();  // XcSHA*, XcHMAC (kernel_crypto.cpp); register_kernel calls it
// The I/O manager (kernel_io.cpp): \\Device\\CdRom0 is `disc` (read-only), the
// hard disk's partitions are data/partition1..6.
struct IoConfig {
    std::filesystem::path disc, data;
    bool warm_disc = false;  // read the disc's files through once in the background, so the system has them in memory
    uint64_t warm_limit = UINT64_MAX;  // at most so many bytes of them
    std::filesystem::path mods = {};   // the folder of the mods (platform/mods.hpp); empty: none
};
void register_kernel_io(const IoConfig& cfg);
// Nanoseconds the calling guest thread has spent reading the game's files since
// its last call (the long-frame log's: the thread that shows the frames).
uint64_t take_file_read_ns();
// Until the files the game closed are closed on the host, and the save
// history's copies written (both on a thread of their own: kernel_io.cpp).
void finish_file_work();
void finish_file_work_within(std::chrono::milliseconds limit);  // or give up on it: for a program ending badly
// The lifted function a host code address is in (its guest address, 0: none)
// and how far into it: run.cpp's, which has the generated table.
inline uint32_t (*g_lifted_function_at)(uintptr_t pc, uintptr_t* offset) = nullptr;
// Where a fault at `pc` was: the program's own offset, the game's function and
// the guest's registers. No allocation, no formatting: a signal handler's.
size_t describe_fault(char* out, size_t size, uintptr_t pc);
#if !defined(_WIN32)
uintptr_t fault_pc(const void* ucontext);  // the instruction a signal's third argument names, 0 if unknown
#endif
// The right to write the process's last report (crash.cpp): true for the first
// thread that asks. Another one waits here for the first to end the process;
// false for a failure inside the report itself.
bool claim_report();
// Fills in the object behind a kernel data export (XeImageFileName,
// HalDiskCachePartitionCount …) at `addr`, which its thunk slot points to.
void init_kernel_data(rt::Context& c, uint32_t ordinal, uint32_t addr);
// What the game last printed (OutputDebugStringA, DbgPrint) is kept for the stop its own failed checks end in
// (DbgBreakPoint), whose words these are.
void note_guest_message(const std::string& text);
std::string failed_check_text(uint32_t caller);
// DbgPrint's message, from its arguments on the guest's stack.
std::string debug_print_text(const rt::Context& c);
// The XBE's sections, for XeLoadSection and XeUnloadSection, which take the
// section header's guest address. Those not preloaded ($$XTIMAGE and the
// like) keep their file data in `bytes` and are read in on the first load.
struct DemandSection {
    uint32_t header, va, vsize;
    std::vector<uint8_t> bytes;  // the section's file data
};
void set_demand_sections(std::vector<DemandSection> sections);
// Counts a preloaded section as loaded, as the kernel's loader does at boot.
void preload_section(rt::Context& c, uint32_t header);

// Contiguous memory (MmAllocateContiguousMemory and the runtime's own guest
// objects): committed, top-down, below kPhysicalLimit; 0 if there's no room.
inline constexpr uint32_t kPhysicalLimit = 0x10000000u;
uint32_t contiguous(uint32_t bytes, uint32_t lowest, uint32_t highest, uint32_t align, uint32_t protect,
                    bool report_failure = true);

// ---- Threads. fs points at the KPCR, whose PrcbData.CurrentThread (+0x28)
// is the running thread's KTHREAD (kernel.cpp).
inline constexpr uint32_t kKThreadSize = 0x200;
// tls_size: the thread's TLS block, at the top of its stack (KTHREAD.TlsData).
void init_main_thread(rt::Context& c, uint32_t kpcr, uint32_t kthread, uint32_t stack_top, uint32_t stack_size,
                      uint32_t tls_size);
uint32_t current_thread(const rt::Context& c);

// ---- Guest RAM (guest_ram.cpp): ram_size bytes, seen at 0 and again at
// rt::kRamCachedAlias and rt::kRamWriteCombinedAlias, in a 4 GB host
// reservation whose base is returned (the guest's address 0). Pages start
// zero and cost nothing until touched. Null with the reason in *error.
uint8_t* map_guest_ram(uint32_t ram_size, std::string* error);
// The host pages under the guest's virtual memory [at, at + size): made
// accessible, or given back (only those the range covers whole).
void commit_guest_pages(uint32_t at, uint32_t size);
void free_guest_pages(uint32_t at, uint32_t size);
// Writes guest memory to a file, each byte at its guest address: RAM and the
// virtual memory in use. False if the file couldn't be written.
bool write_guest_memory(std::FILE* f);
// The host pages wholly inside guest RAM [at, at + size), at address 0 (not
// the kernel's windows), made read-only: a write there then stops the
// runtime, naming the address. False with the reason in *error.
bool protect_guest_pages(uint32_t at, uint32_t size, std::string* error);

// ---- Device registers lifted code reads or writes (rt::mmio_read32 and
// rt::mmio_write32). An unregistered register stops the runtime, named.
using MmioRead = uint32_t (*)();
void register_mmio_read(uint32_t addr, const char* name, MmioRead fn);

// ---- XDK library symbols: the functions and variables of the Microsoft
// libraries linked into the game (D3D8, DSOUND, XACT …), by address.
struct XdkSymbol {
    uint32_t address;
    const char* library;
    const char* name;
};
const XdkSymbol* xdk_symbol(uint32_t guest_addr);
// The first symbol of that name. (With the tests' tables, a name not there
// is given a made-up address unless `made_up` is false.)
const XdkSymbol* xdk_symbol(std::string_view name, bool made_up = true);
// The build's tables, from what `qilin lift` found in it (gen::kXdkSymbols
// and gen::kBuildAddresses, set by the start-up before anything registers):
// the XDK symbols, and the addresses the runtime hooks or calls by name.
struct BuildAddress {
    std::string name;
    uint32_t address;
};
void set_build_tables(std::vector<XdkSymbol> symbols, std::vector<BuildAddress> addresses);
// That address in this build; a name the lift didn't find stops the runtime, named.
uint32_t build_address(std::string_view name);
// The same, or 0 where the lift recorded none (another game's build: the
// hooks shared by the games ask for Road Rage's).
uint32_t find_build_address(std::string_view name);
// The tests' tables, without a lifted build: every XDK name the replacements
// look up, at made-up function addresses from 0x00F00000 (D3D's variables at
// the pinned build's addresses, which the tests' memory has room for), and
// the build addresses made up too, from 0x00F80000.
void use_test_build_tables();
// The argument bytes a named library function pops when it returns in this
// build (xdk_ret_bytes.inc, read from its code), or -1 where that isn't known.
int xdk_ret_bytes(std::string_view name);

// ---- Reports.
struct Region {
    uint32_t lo, hi;
    std::string name;
};
void set_regions(std::vector<Region> regions, bool use_road_rage_symbols);  // for describe()
std::string describe(uint32_t guest_addr);      // "kernel NtCreateFile (ordinal 190)", "D3D8 D3DDevice_Clear (00176970)", "XAPI code at ..."
rt::Context* current_context();
void set_current(rt::Context* c);               // the context trap() reports registers from

}  // namespace qilin::host
