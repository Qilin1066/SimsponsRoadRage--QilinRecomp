// The lifted XAPI switches the guest stack. Win32 fibers keep the C++
// callers of that code suspended on the same scheduler thread.
#include "crash_tag_team_racing_build.hpp"
#include "host.hpp"
#include "scarface_build.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <exception>
#include <map>
#include <mutex>
#include <utility>
#endif

namespace qilin::host::guest_fibers {

#if defined(_WIN32)
namespace {

struct FiberThread;

struct Fiber {
    FiberThread* owner;
    void* handle;
};

struct FiberRegistry {
    std::mutex mutex;
    std::map<uint32_t, Fiber> by_guest_address;
};

FiberRegistry& registry() {
    static auto* fibers = new FiberRegistry;  // scheduler threads may still be alive at process exit
    return *fibers;
}

struct FiberThread {
    rt::Context* context = nullptr;
    void* root = nullptr;
    uint32_t current_guest = 0;  // protected by the registry mutex
    uint32_t entry = 0;
    bool converted = false;
    std::exception_ptr failure;

    ~FiberThread() {
        if (!root) return;
        FiberRegistry& fibers = registry();
        {
            std::lock_guard lock(fibers.mutex);
            for (auto it = fibers.by_guest_address.begin(); it != fibers.by_guest_address.end();) {
                if (it->second.owner != this) {
                    ++it;
                    continue;
                }
                if (it->second.handle != root) ::DeleteFiber(it->second.handle);
                it = fibers.by_guest_address.erase(it);
            }
        }
        if (converted) ::ConvertFiberToThread();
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

void WINAPI start(void* data) {
    auto& owner = *static_cast<FiberThread*>(data);
    rt::Context& c = *owner.context;
    try {
        rt::call(c, owner.entry);
        rt::trap(owner.entry, "guest fiber startup returned");
    } catch (...) {
        // The scheduler catches thread exit on its original C++ stack.
        owner.failure = std::current_exception();
    }
    ::SwitchToFiber(owner.root);
    rt::trap(owner.entry, "resumed an exited guest fiber");
}

}  // namespace

void before_switch(rt::Context& c, uint32_t fn) {
    if (thread.root) return;
    const uint32_t guest = current_guest_fiber(c, fn);
    if (!guest || current_context() != &c) rt::trap(fn, "fiber switch without a converted guest thread");

    FiberRegistry& fibers = registry();
    std::lock_guard lock(fibers.mutex);
    if (fibers.by_guest_address.contains(guest)) rt::trap(fn, "fiber belongs to a different guest thread");
    thread.converted = !::IsThreadAFiber();
    thread.root = thread.converted ? ::ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH) : GetCurrentFiber();
    if (!thread.root) rt::trap(fn, "could not convert the scheduler thread to a Win32 fiber");
    thread.context = &c;
    thread.current_guest = guest;
    thread.entry = fn == scarface::kSwitchToFiber ? scarface::kFiberStart : crash_tag_team_racing::kFiberStart;
    fibers.by_guest_address.emplace(guest, Fiber{&thread, thread.root});
}

void after_switch(rt::Context& c, uint32_t fn) {
    const uint32_t guest = current_guest_fiber(c, fn);
    if (!guest || thread.context != &c) rt::trap(fn, "fiber switch without a destination or scheduler context");

    void* handle;
    {
        FiberRegistry& fibers = registry();
        std::lock_guard lock(fibers.mutex);
        auto it = fibers.by_guest_address.find(guest);
        if (it == fibers.by_guest_address.end()) {
            if (c.ret_to != thread.entry) rt::trap(fn, "guest fiber resumed without a native stack");
            handle = ::CreateFiberEx(0, 0, FIBER_FLAG_FLOAT_SWITCH, start, &thread);
            if (!handle) rt::trap(fn, "could not allocate a Win32 stack for the guest fiber");
            fibers.by_guest_address.emplace(guest, Fiber{&thread, handle});
        } else {
            if (it->second.owner != &thread) rt::trap(fn, "attempted to switch to another guest thread's fiber");
            handle = it->second.handle;
        }
        thread.current_guest = guest;
    }
    if (handle != GetCurrentFiber()) ::SwitchToFiber(handle);
    if (thread.failure) std::rethrow_exception(std::exchange(thread.failure, std::exception_ptr{}));
}

void before_delete(rt::Context& c, uint32_t fn) {
    const uint32_t guest = arg(c, 0);
    FiberRegistry& fibers = registry();
    std::lock_guard lock(fibers.mutex);
    const auto it = fibers.by_guest_address.find(guest);
    if (it == fibers.by_guest_address.end()) return;  // created in the guest and never run
    const Fiber& fiber = it->second;
    if (fiber.handle == fiber.owner->root || guest == fiber.owner->current_guest)
        rt::trap(fn, "attempted to delete a root or running guest fiber");
    ::DeleteFiber(fiber.handle);
    fibers.by_guest_address.erase(it);
}

#else

void before_switch(rt::Context&, uint32_t fn) { rt::trap(fn, "stackful guest fibers currently require Windows"); }
void after_switch(rt::Context&, uint32_t fn) { rt::trap(fn, "stackful guest fibers currently require Windows"); }
void before_delete(rt::Context&, uint32_t) {}

#endif
}  // namespace qilin::host::guest_fibers
