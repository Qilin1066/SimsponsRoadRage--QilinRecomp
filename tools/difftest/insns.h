// One trial of insns.py: the state before, or after (REC_FMT there).
#pragma once
#include <cstdint>

struct State {
    uint32_t fn;
    uint32_t fault;    // 1: it faulted or trapped; 2: no such function
    uint32_t reg[8];   // eax ecx edx ebx esp ebp esi edi
    uint32_t cw, sw, top, valid;  // valid: bit p, physical register p holds a value
    uint64_t mm[8];
    uint64_t st[8];    // doubles' bits, physical order: before, and after on the lifted side
    uint64_t st80[16]; // after on the processor: significand, then sign and exponent
    uint32_t xmm[32];
    uint8_t mem[512];
};
static_assert(sizeof(State) == 56 + 64 + 64 + 128 + 128 + 512);
constexpr uint32_t kBuffer = 0x0A000000, kText = 0x11000;
