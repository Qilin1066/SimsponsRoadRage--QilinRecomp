// The lifted XAPI switches the guest stack. A native context keeps the
// suspended C++ frames on the same scheduler thread.
#if defined(__APPLE__) && defined(__x86_64__) && !defined(QILIN_IOS)
// Darwin's <ucontext.h> requires X/Open declarations and libc extensions.
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#endif

#include "crash_tag_team_racing_build.hpp"
#include "host.hpp"
#include "scarface_build.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif (defined(__linux__) && defined(__GLIBC__) && (defined(__x86_64__) || defined(__aarch64__))) || \
      (defined(__APPLE__) && !defined(QILIN_IOS) && (defined(__x86_64__) || (defined(__aarch64__) && !defined(__arm64e__))))
#define QILIN_GUEST_FIBERS_POSIX
#include <sys/mman.h>
#include <unistd.h>
#if defined(__APPLE__) && defined(__aarch64__)
#define QILIN_GUEST_FIBERS_APPLE_ARM64
#include <cstddef>
#else
#include <ucontext.h>
#endif
#endif

#if defined(_WIN32) || defined(QILIN_GUEST_FIBERS_POSIX)
#include <exception>
#include <map>
#include <mutex>
#include <utility>
#endif

namespace qilin::host::guest_fibers {

#if defined(QILIN_GUEST_FIBERS_APPLE_ARM64)
extern "C" void qilin_swap_guest_fiber(void* from, const void* to) noexcept;
#endif

#if defined(_WIN32) || defined(QILIN_GUEST_FIBERS_POSIX)
namespace {

[[noreturn]] void start();

#if defined(_WIN32)
void WINAPI windows_start(void*) {
    // The room a stack overflow's report needs belongs to the fiber, not to
    // its thread: a new one has none, and ended the program unsaid.
    guard_thread_stack();
    start();
}

struct NativeContext {
    void* handle = nullptr;
    bool root = false;
    bool converted = false;

    ~NativeContext() {
        if (!handle) return;
        if (!root) ::DeleteFiber(handle);
        else if (converted) ::ConvertFiberToThread();
    }

    bool create_root() {
        root = true;
        converted = !::IsThreadAFiber();
        handle = converted ? ::ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH) : GetCurrentFiber();
        return handle != nullptr;
    }

    bool create_child() {
        handle = ::CreateFiberEx(0, 0, FIBER_FLAG_FLOAT_SWITCH, windows_start, nullptr);
        return handle != nullptr;
    }

    bool switch_to(NativeContext& dst) {
        ::SwitchToFiber(dst.handle);
        return true;
    }
};

#else

// The scheduler's native threads have 16 MiB stacks. Match that for guest
// fibers, with a guard page at each end. The mapping owns the entire stack
// until its suspended fiber is deleted or its scheduler thread exits.
struct NativeStack {
    void* mapping = MAP_FAILED;
    size_t mapping_size = 0;
    void* base = nullptr;
    size_t size = 0;

    NativeStack() = default;
    NativeStack(const NativeStack&) = delete;
    NativeStack& operator=(const NativeStack&) = delete;

    ~NativeStack() {
        if (mapping != MAP_FAILED) ::munmap(mapping, mapping_size);
    }

    bool allocate() {
        const long page_size = ::sysconf(_SC_PAGESIZE);
        if (page_size <= 0) return false;
        const size_t page = size_t(page_size);
        constexpr size_t capacity = size_t{16} << 20;
        size = ((capacity + page - 1) / page) * page;
        mapping_size = size + 2 * page;
        mapping = ::mmap(nullptr, mapping_size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapping == MAP_FAILED) return false;
        base = static_cast<unsigned char*>(mapping) + page;
        return ::mprotect(base, size, PROT_READ | PROT_WRITE) == 0;
    }
};

#if defined(QILIN_GUEST_FIBERS_APPLE_ARM64)

// Darwin's ARM64 libc does not implement ucontext for this use. This switch
// saves the nonvolatile AArch64 registers and FP environment at a normal C++
// call boundary. x18 is reserved by Darwin and stays untouched.
struct Arm64Context {
    uint64_t x19_to_x30[12]{};
    uint64_t sp = 0, fpcr = 0, fpsr = 0;
    uint64_t d8_to_d15[8]{};
    uintptr_t entry = 0;
};
static_assert(offsetof(Arm64Context, sp) == 96 && offsetof(Arm64Context, fpcr) == 104 &&
              offsetof(Arm64Context, fpsr) == 112 && offsetof(Arm64Context, d8_to_d15) == 120 &&
              offsetof(Arm64Context, entry) == 184);

__asm__(
    ".text\n"
    ".p2align 2\n"
    ".globl _qilin_swap_guest_fiber\n"
    ".private_extern _qilin_swap_guest_fiber\n"
    "_qilin_swap_guest_fiber:\n"
    ".cfi_startproc\n"
    "stp x19, x20, [x0, #0]\n"
    "stp x21, x22, [x0, #16]\n"
    "stp x23, x24, [x0, #32]\n"
    "stp x25, x26, [x0, #48]\n"
    "stp x27, x28, [x0, #64]\n"
    "stp x29, x30, [x0, #80]\n"
    "mov x9, sp\n"
    "mrs x10, fpcr\n"
    "mrs x11, fpsr\n"
    "stp x9, x10, [x0, #96]\n"
    "str x11, [x0, #112]\n"
    "stp d8, d9, [x0, #120]\n"
    "stp d10, d11, [x0, #136]\n"
    "stp d12, d13, [x0, #152]\n"
    "stp d14, d15, [x0, #168]\n"
    "str xzr, [x0, #184]\n"
    "ldp d8, d9, [x1, #120]\n"
    "ldp d10, d11, [x1, #136]\n"
    "ldp d12, d13, [x1, #152]\n"
    "ldp d14, d15, [x1, #168]\n"
    "ldp x9, x10, [x1, #96]\n"
    "ldr x11, [x1, #112]\n"
    "msr fpcr, x10\n"
    "msr fpsr, x11\n"
    "ldp x19, x20, [x1, #0]\n"
    "ldp x21, x22, [x1, #16]\n"
    "ldp x23, x24, [x1, #32]\n"
    "ldp x25, x26, [x1, #48]\n"
    "ldp x27, x28, [x1, #64]\n"
    "ldp x29, x30, [x1, #80]\n"
    "ldr x16, [x1, #184]\n"
    "mov sp, x9\n"
    // The link register now belongs to the destination stack.
    ".cfi_undefined x30\n"
    "cbnz x16, 1f\n"
    "ret\n"
    "1: br x16\n"
    ".cfi_endproc\n"
);

struct NativeContext {
    NativeStack stack;
    Arm64Context state{};

    bool create_root() { return true; }  // first switch saves the scheduler stack

    bool create_child() {
        if (!stack.allocate()) return false;
        state.sp = (reinterpret_cast<uintptr_t>(stack.base) + stack.size) & ~uintptr_t{15};
        state.entry = reinterpret_cast<uintptr_t>(&start);
        __asm__ volatile("mrs %0, fpcr" : "=r"(state.fpcr));
        __asm__ volatile("mrs %0, fpsr" : "=r"(state.fpsr));
        return true;
    }

    bool switch_to(NativeContext& dst) {
        qilin_swap_guest_fiber(&state, &dst.state);
        return true;
    }
};

#else

#if defined(__APPLE__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
struct NativeContext {
    NativeStack stack;
    ucontext_t state{};

    bool create_root() { return true; }  // first switch saves the scheduler stack

    bool create_child() {
        if (!stack.allocate() || ::getcontext(&state) != 0) return false;
        state.uc_stack.ss_sp = stack.base;
        state.uc_stack.ss_size = stack.size;
        state.uc_stack.ss_flags = 0;
        state.uc_link = nullptr;
        // makecontext's variadic arguments are ints. The C++ trampoline
        // reads the owning scheduler thread via TLS instead of passing a pointer.
        ::makecontext(&state, start, 0);
        return true;
    }

    bool switch_to(NativeContext& dst) { return ::swapcontext(&state, &dst.state) == 0; }
};
#if defined(__APPLE__)
#pragma clang diagnostic pop
#endif
#endif
#endif

struct FiberThread;

struct Fiber {
    explicit Fiber(FiberThread* thread) : owner(thread) {}
    FiberThread* owner;
    NativeContext native;
};

struct FiberRegistry {
    std::mutex mutex;
    // Contexts never move. Some libc implementations save pointers to fields
    // within ucontext_t, and suspended stacks may hold pointers to their nodes.
    std::map<uint32_t, Fiber> by_guest_address;
};

FiberRegistry& registry() {
    static auto* fibers = new FiberRegistry;  // scheduler threads may still be alive at process exit
    return *fibers;
}

struct FiberThread {
    rt::Context* context = nullptr;
    Fiber* root = nullptr;
    Fiber* current = nullptr;  // protected by the registry mutex
    uint32_t root_guest = 0;
    uint32_t entry = 0;
    std::exception_ptr failure;

    ~FiberThread() {
        if (!root) return;
        FiberRegistry& fibers = registry();
        std::lock_guard lock(fibers.mutex);
        for (auto it = fibers.by_guest_address.begin(); it != fibers.by_guest_address.end();) {
            if (it->second.owner == this && &it->second != root) it = fibers.by_guest_address.erase(it);
            else ++it;
        }
        // On Windows, converting back to an ordinary thread happens last.
        fibers.by_guest_address.erase(root_guest);
    }
};

thread_local FiberThread thread;

uint32_t current_guest_fiber(rt::Context& c, uint32_t fn) {
    const rt::Mem m{c.mem, c.mem_size};
    const uint32_t index_address = fn == scarface::kSwitchToFiber ? scarface::kXapiTlsIndex : crash_tag_team_racing::kXapiTlsIndex;
    const uint32_t tls_vector = rt::ld32(m, c.fs_base + 4, fn);
    const uint32_t tls_index = rt::ld32(m, index_address, fn);
    const uint32_t xapi_tls = rt::ld32(m, tls_vector + 4 * tls_index, fn);
    return rt::ld32(m, xapi_tls + 0x10, fn);
}

[[noreturn]] void start() {
    try {
        rt::call(*thread.context, thread.entry);
        rt::trap(thread.entry, "guest fiber startup returned");
    } catch (...) {
        // The scheduler catches thread exit on its original C++ stack.
        thread.failure = std::current_exception();
    }
    Fiber* exited;
    {
        std::lock_guard lock(registry().mutex);
        exited = thread.current;
        thread.current = thread.root;
    }
    exited->native.switch_to(thread.root->native);
    // Switching failed, or a fiber that already exited was resumed.
    std::terminate();
}

}  // namespace

void before_switch(rt::Context& c, uint32_t fn) {
    if (thread.root) return;
    const uint32_t guest = current_guest_fiber(c, fn);
    if (!guest || current_context() != &c) rt::trap(fn, "fiber switch without a converted guest thread");

    FiberRegistry& fibers = registry();
    std::lock_guard lock(fibers.mutex);
    const auto [it, inserted] = fibers.by_guest_address.try_emplace(guest, &thread);
    if (!inserted) rt::trap(fn, "fiber belongs to a different guest thread");
    thread.root = thread.current = &it->second;
    thread.root_guest = guest;
    if (!thread.root->native.create_root()) rt::trap(fn, "could not capture the scheduler thread's native fiber");
    thread.context = &c;
    thread.entry = fn == scarface::kSwitchToFiber ? scarface::kFiberStart : crash_tag_team_racing::kFiberStart;
}

void after_switch(rt::Context& c, uint32_t fn) {
    const uint32_t guest = current_guest_fiber(c, fn);
    if (!guest || thread.context != &c) rt::trap(fn, "fiber switch without a destination or scheduler context");

    Fiber* previous;
    Fiber* next;
    {
        FiberRegistry& fibers = registry();
        std::lock_guard lock(fibers.mutex);
        auto it = fibers.by_guest_address.find(guest);
        if (it == fibers.by_guest_address.end()) {
            if (c.ret_to != thread.entry) rt::trap(fn, "guest fiber resumed without a native stack");
            it = fibers.by_guest_address.try_emplace(guest, &thread).first;
            if (!it->second.native.create_child()) {
                fibers.by_guest_address.erase(it);
                rt::trap(fn, "could not allocate a native stack for the guest fiber");
            }
        } else if (it->second.owner != &thread) {
            rt::trap(fn, "attempted to switch to another guest thread's fiber");
        }
        previous = thread.current;
        next = thread.current = &it->second;
    }
    if (previous != next && !previous->native.switch_to(next->native)) {
        std::lock_guard lock(registry().mutex);
        thread.current = previous;
        rt::trap(fn, "could not switch to the guest fiber's native stack");
    }
    if (thread.failure) std::rethrow_exception(std::exchange(thread.failure, std::exception_ptr{}));
}

void before_delete(rt::Context& c, uint32_t fn) {
    const uint32_t guest = arg(c, 0);
    FiberRegistry& fibers = registry();
    std::lock_guard lock(fibers.mutex);
    const auto it = fibers.by_guest_address.find(guest);
    if (it == fibers.by_guest_address.end()) return;  // created in the guest and never run
    const Fiber& fiber = it->second;
    // The registry lock is released during a switch. Only the owning
    // scheduler thread can safely destroy one of its suspended stacks.
    if (fiber.owner != &thread) rt::trap(fn, "attempted to delete another guest thread's fiber");
    if (&fiber == thread.root || &fiber == thread.current) rt::trap(fn, "attempted to delete a root or running guest fiber");
    fibers.by_guest_address.erase(it);
}

#else

void before_switch(rt::Context&, uint32_t fn) { rt::trap(fn, "stackful guest fibers are unavailable on this host"); }
void after_switch(rt::Context&, uint32_t fn) { rt::trap(fn, "stackful guest fibers are unavailable on this host"); }
void before_delete(rt::Context&, uint32_t) {}

#endif
}  // namespace qilin::host::guest_fibers
