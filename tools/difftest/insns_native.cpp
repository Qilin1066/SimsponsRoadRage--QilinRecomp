// The processor's half of insns.py, a 32-bit Windows program: runs each state
// through the assembled bytes.
//   native <states> <out> <code>
#include <windows.h>

#include <cstdio>
#include <cstring>

#include "insns.h"

namespace {
alignas(16) uint8_t g_fpu[108];
uint32_t g_reg[8], g_xmm[32], g_fn, g_host_esp;

// A fault in the code under test ends the trial: back to the caller's stack, marked.
LONG CALLBACK on_fault(EXCEPTION_POINTERS* e);

extern "C" uint32_t run_case();
extern "C" void case_fault();
extern "C" {
uint32_t* q_reg = g_reg;
uint32_t* q_xmm = g_xmm;
uint8_t* q_fpu = g_fpu;
uint32_t q_fn, q_host_esp, q_guest_esp, q_eax;
}
__asm__(R"(
.intel_syntax noprefix
.globl _run_case
_run_case:
    pushad
    mov [_q_host_esp], esp
    mov eax, [_q_fpu]
    frstor [eax]
    mov eax, [_q_xmm]
    movups xmm0, [eax]
    movups xmm1, [eax+16]
    movups xmm2, [eax+32]
    movups xmm3, [eax+48]
    movups xmm4, [eax+64]
    movups xmm5, [eax+80]
    movups xmm6, [eax+96]
    movups xmm7, [eax+112]
    mov eax, [_q_reg]
    mov ecx, [eax+4]
    mov edx, [eax+8]
    mov ebx, [eax+12]
    mov ebp, [eax+20]
    mov esi, [eax+24]
    mov edi, [eax+28]
    mov esp, [eax+16]
    mov eax, [eax]
    call dword ptr [_q_fn]
    mov [_q_guest_esp], esp
    mov esp, [_q_host_esp]
    mov [_q_eax], eax
    mov eax, [_q_reg]
    mov [eax+4], ecx
    mov [eax+8], edx
    mov [eax+12], ebx
    mov [eax+20], ebp
    mov [eax+24], esi
    mov [eax+28], edi
    mov ecx, [_q_guest_esp]
    mov [eax+16], ecx
    mov ecx, [_q_eax]
    mov [eax], ecx
    mov eax, [_q_xmm]
    movups [eax], xmm0
    movups [eax+16], xmm1
    movups [eax+32], xmm2
    movups [eax+48], xmm3
    movups [eax+64], xmm4
    movups [eax+80], xmm5
    movups [eax+96], xmm6
    movups [eax+112], xmm7
    mov eax, [_q_fpu]
    fnsave [eax]
    cld
    popad
    xor eax, eax
    ret
.globl _case_fault
_case_fault:
    mov esp, [_q_host_esp]
    fninit
    cld
    popad
    mov eax, 1
    ret
.att_syntax
)");

uint8_t* g_code = nullptr;
size_t g_code_size = 0;

LONG CALLBACK on_fault(EXCEPTION_POINTERS* e) {
    const uint32_t at = e->ContextRecord->Eip;
    if (at - uint32_t(reinterpret_cast<uintptr_t>(g_code)) >= g_code_size) return EXCEPTION_CONTINUE_SEARCH;
    e->ContextRecord->Eip = uint32_t(reinterpret_cast<uintptr_t>(&case_fault));
    return EXCEPTION_CONTINUE_EXECUTION;
}

void to80(uint64_t d, uint8_t* out) {  // exact: every double is an extended real
    double v;
    std::memcpy(&v, &d, 8);
    uint64_t mant;
    uint16_t se;
    const uint32_t e = uint32_t(d >> 52) & 0x7FF;
    const uint64_t frac = d & 0x000FFFFFFFFFFFFFull;
    if (e == 0x7FF) mant = (1ull << 63) | (frac << 11), se = 0x7FFF;
    else if (e) mant = (1ull << 63) | (frac << 11), se = uint16_t(e + 15360);
    else if (!frac) mant = 0, se = 0;
    else {
        const int sh = __builtin_clzll(frac);
        mant = frac << sh, se = uint16_t(15372 - sh);
    }
    se |= uint16_t((d >> 63) << 15);
    std::memcpy(out, &mant, 8);
    std::memcpy(out + 8, &se, 2);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    std::FILE* in = std::fopen(argv[1], "rb");
    std::FILE* out = std::fopen(argv[2], "wb");
    std::FILE* code = std::fopen(argv[3], "rb");
    if (!in || !out || !code) return 2;
    std::fseek(code, 0, SEEK_END);
    g_code_size = size_t(std::ftell(code));
    std::rewind(code);
    g_code = static_cast<uint8_t*>(VirtualAlloc(nullptr, g_code_size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    // The state's stack lies in the buffer, and the system puts a fault's record on it: room below for that.
    constexpr uint32_t room = 0x10000;
    auto* const memory = VirtualAlloc(reinterpret_cast<void*>(kBuffer - room), 0x10000 + room, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    auto* const buffer = static_cast<uint8_t*>(memory) + room;
    if (!g_code || !memory || std::fread(g_code, 1, g_code_size, code) != g_code_size) {
        std::fprintf(stderr, "insns: no memory at %08X\n", kBuffer);
        return 2;
    }
    AddVectoredExceptionHandler(1, on_fault);
    State s;
    while (std::fread(&s, sizeof s, 1, in) == 1) {
        const bool mmx = s.valid == 0;
        std::memset(g_fpu, 0, sizeof g_fpu);
        uint32_t tags = 0;
        for (uint32_t p = 0; p < 8; ++p)
            if (!(s.valid >> p & 1)) tags |= 3u << (2 * p);
        const uint32_t env[3] = {s.cw, s.top << 11, tags};
        std::memcpy(g_fpu, env, sizeof env);
        for (uint32_t i = 0; i < 8; ++i) {
            const uint32_t p = (s.top + i) & 7;
            uint8_t* r = g_fpu + 28 + 10 * i;
            if (mmx) {
                std::memcpy(r, &s.mm[p], 8);
                r[8] = r[9] = 0xFF;
            } else {
                to80(s.st[p], r);
            }
        }
        std::memcpy(g_reg, s.reg, sizeof g_reg);
        std::memcpy(g_xmm, s.xmm, sizeof g_xmm);
        std::memcpy(buffer, s.mem, sizeof s.mem);
        q_fn = uint32_t(reinterpret_cast<uintptr_t>(g_code)) + (s.fn - kText);
        s.fault = run_case();
        std::memcpy(s.reg, g_reg, sizeof g_reg);
        std::memcpy(s.xmm, g_xmm, sizeof g_xmm);
        std::memcpy(s.mem, buffer, sizeof s.mem);
        uint32_t after[3];
        std::memcpy(after, g_fpu, sizeof after);
        s.cw = after[0] & 0xFFFF;
        s.sw = after[1] & 0xFFFF;
        s.top = (after[1] >> 11) & 7;
        s.valid = 0;
        for (uint32_t p = 0; p < 8; ++p)
            if ((after[2] >> (2 * p) & 3) != 3) s.valid |= 1u << p;
        for (uint32_t i = 0; i < 8; ++i) {
            const uint32_t p = (s.top + i) & 7;
            uint16_t se;
            std::memcpy(&s.st80[2 * p], g_fpu + 28 + 10 * i, 8);
            std::memcpy(&se, g_fpu + 36 + 10 * i, 2);
            s.st80[2 * p + 1] = se;
            s.mm[p] = s.st80[2 * p];
        }
        if (std::fwrite(&s, sizeof s, 1, out) != 1) return 2;
    }
    return std::fclose(out) == 0 ? 0 : 2;
}
