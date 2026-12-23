// The lifted half of insns.py: runs each state through the lifted function.
//   lifted <states> <out>
#include <cstdio>
#include <cstring>
#include <vector>

#include "guest.hpp"
#include "insns.h"

namespace {
struct Trap {};
}  // namespace

namespace qilin::rt {
void trap(uint32_t, const char*) { throw Trap{}; }
void preempt() {}
uint32_t mmio_read32(uint32_t, uint32_t) { throw Trap{}; }
void mmio_write32(uint32_t, uint32_t, uint32_t) { throw Trap{}; }
uint64_t rdtsc(uint32_t) { return 0; }
void after_return(Context&, uint32_t) {}
void before_entry(Context&, uint32_t) {}
void call_unlifted(Context&, uint32_t) { throw Trap{}; }
}  // namespace qilin::rt

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    std::FILE* in = std::fopen(argv[1], "rb");
    std::FILE* out = std::fopen(argv[2], "wb");
    if (!in || !out) return 2;
    std::vector<uint8_t> memory(size_t(kBuffer) + 0x10000);
    State s;
    while (std::fread(&s, sizeof s, 1, in) == 1) {
        qilin::rt::Context c{};
        uint32_t* const regs[] = {&c.eax, &c.ecx, &c.edx, &c.ebx, &c.esp, &c.ebp, &c.esi, &c.edi};
        for (int k = 0; k < 8; ++k) *regs[k] = s.reg[k];
        std::memcpy(c.xmm, s.xmm, sizeof s.xmm);
        std::memcpy(c.st, s.st, sizeof s.st);
        std::memcpy(c.mm, s.mm, sizeof s.mm);
        c.ftop = s.top;
        c.ftag = qilin::rt::ftag_rel(s.valid, s.top);
        c.fpcw = s.cw;
        c.mem = memory.data();
        c.mem_size = memory.size();
        std::memcpy(memory.data() + kBuffer, s.mem, sizeof s.mem);
        c.esp -= 4;  // the return address
        const auto* e = qilin::gen::lookup(s.fn);
        s.fault = e ? 0 : 2;
        if (e) {
            try {
                e->fn(c);
            } catch (const Trap&) {
                s.fault = 1;
            }
        }
        for (int k = 0; k < 8; ++k) s.reg[k] = *regs[k];
        std::memcpy(s.xmm, c.xmm, sizeof s.xmm);
        std::memcpy(s.st, c.st, sizeof s.st);
        std::memcpy(s.mm, c.mm, sizeof s.mm);
        s.cw = c.fpcw & 0xFFFFu;
        s.sw = c.fpsw;
        s.top = c.ftop;
        s.valid = qilin::rt::ftag_phys(c.ftag, c.ftop);
        std::memcpy(s.mem, memory.data() + kBuffer, sizeof s.mem);
        if (std::fwrite(&s, sizeof s, 1, out) != 1) return 2;
    }
    return std::fclose(out) == 0 ? 0 : 2;
}
