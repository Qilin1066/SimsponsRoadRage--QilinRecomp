// XAPI compatibility startup for Xbox titles using the host's flat guest model.
#pragma once

#include "host.hpp"

namespace qilin::host {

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
