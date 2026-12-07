// XAPI compatibility startup for Xbox titles using the host's flat guest model.
#pragma once

#include "host.hpp"

namespace qilin::host {

// Registered only for an exact supported executable, after the runner's hash
// check. A host-mounted extracted disc has no physical DVD security sector or
// drive challenge state for XAPI to verify. The host has already identified it.
// Hit & Run's retail helper is a no-argument NTSTATUS routine. Keep the
// validation gate with the binding, so an unverified executable cannot install
// this compatibility handler. This does not authenticate the disc's assets.
inline bool register_xapi_mounted_disc(uint32_t address, bool executable_verified) {
    if (!address || !executable_verified) return false;
    register_hle(address, "XAPI mounted disc", [](rt::Context& c) { ret(c, 0, 0); });
    return true;
}

// Original XAPI may patch an old console kernel and install a temporary code
// descriptor. The host owns both the kernel and guest address-space layout.
// Preserve the initial descriptor pair so XAPI skips its restore path.
template<uint32_t SavedDescriptor>
void xapi_flat_startup(rt::Context& c) {
    const rt::Mem m{c.mem, c.mem_size};
    if (rt::ld32(m, SavedDescriptor, 0) || rt::ld32(m, SavedDescriptor + 4, 0))
        rt::trap(c.ret_to, "XAPI: a saved Xbox code descriptor is unexpected in the flat guest");
    ret(c, c.eax, 0);
}

}  // namespace qilin::host
