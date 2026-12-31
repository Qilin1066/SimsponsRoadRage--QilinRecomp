#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>

// The kernel of the alpha development kits numbers its exports otherwise than
// the released one: both lists are in the order of the names, and names came
// and went in between. Which is which was read from the one executable at
// hand (docs/xbe-analysis.md, "The E3 2001 demo"): the functions of its
// libraries that a retail game's have too import the same ones, and the
// others were told by how they are called. An ordinal is translated as the
// executable is read, so everything after deals with the released kernel's.
namespace qilin {

struct AlphaOrdinal {
    uint16_t alpha, release;
};
inline constexpr AlphaOrdinal kAlphaOrdinals[] = {
    {2, 2},     {6, 8},     {12, 14},   {13, 15},   {14, 16},   {15, 17},   {37, 40},   {41, 44},   {42, 46},   {43, 47},
    {45, 49},   {63, 67},   {91, 95},   {93, 97},   {94, 98},   {95, 99},   {96, 100},  {103, 107}, {104, 108}, {105, 109},
    {109, 113}, {115, 119}, {121, 125}, {123, 128}, {124, 129}, {132, 137}, {140, 145}, {145, 149}, {146, 150}, {147, 151},
    {155, 159}, {156, 160}, {157, 161}, {160, 164}, {161, 165}, {162, 166}, {166, 171}, {168, 173}, {170, 175}, {171, 176},
    {172, 177}, {175, 180}, {176, 181}, {178, 183}, {179, 184}, {183, 187}, {185, 189}, {186, 190}, {192, 196}, {194, 198},
    {195, 199}, {196, 200}, {199, 202}, {200, 203}, {204, 207}, {208, 211}, {212, 215}, {214, 217}, {215, 218}, {216, 219},
    {222, 225}, {223, 226}, {230, 233}, {231, 234}, {233, 236}, {243, 246}, {247, 250}, {252, 255}, {255, 258}, {266, 269},
    {273, 277}, {285, 289}, {287, 291}, {290, 294}, {296, 301}, {297, 302}, {300, 305}, {307, 312},
};
// Any other is the alpha kernel's alone (kernel_exports_alpha.inc), or not
// known: it keeps its number above these, which no released export has.
inline constexpr uint32_t kAlphaExports = 1000, kAlphaOrdinalLimit = 400;

constexpr uint32_t release_ordinal(uint32_t alpha) {
    const auto it = std::ranges::lower_bound(kAlphaOrdinals, alpha, {}, &AlphaOrdinal::alpha);
    return it != std::end(kAlphaOrdinals) && it->alpha == alpha ? it->release : kAlphaExports + alpha;
}

}  // namespace qilin
