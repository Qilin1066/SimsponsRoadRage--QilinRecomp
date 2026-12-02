// Indirect-call dispatch for lifted code: rt::call looks the target up in the
// generated hash table (gen::lookup in table.cpp, about 1.3 probes a lookup)
// and falls back to rt::call_unlifted, which the host provides (HLE in the
// runtime, Unicorn in the differential test). Compiled together with the
// generated code.
#include "guest.hpp"

namespace qilin::rt {

void call(Context& c, uint32_t target) {
    if (const gen::Entry* e = gen::lookup(target)) {
        e->fn(c);
        return;
    }
    call_unlifted(c, target);
}

bool is_lifted(uint32_t target) { return gen::lookup(target) != nullptr; }

}  // namespace qilin::rt
