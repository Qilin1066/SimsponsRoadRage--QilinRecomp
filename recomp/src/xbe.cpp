#include "xbe.hpp"
#include "alpha_kernel.hpp"
#include "game_file.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string_view>
#include <tuple>

#include "path.hpp"
#include "strf.hpp"

static_assert(std::endian::native == std::endian::little,
              "qilin reads little-endian guest data with memcpy: big-endian hosts are not supported");

namespace qilin {

namespace {

constexpr uint32_t kRetailEntryKey = 0xA8FC57AB;
constexpr uint32_t kDebugEntryKey = 0x94859D4B;
constexpr uint32_t kRetailThunkKey = 0x5B6D40B6;
constexpr uint32_t kDebugThunkKey = 0xEFB1F152;

// Sections that are not x86 code (a section's flags don't say: .rdata is
// marked executable in this game's XBE). DOLBY is APU DSP microcode; .data1
// and sig are this game's (docs/xbe-analysis.md); BINKDATA and
// dirtydisk_bitmap are the sister game's and harmless here.
constexpr std::array<std::string_view, 10> kNonCode = {".rdata",    ".data",     ".data1",           "sig",    "BINKDATA", "DOLBY",
                                                       "$$XTIMAGE", "$$XSIMAGE", "dirtydisk_bitmap", ".XTLID"};

// Those of an alpha kit's executable ("XE", below): no flags tell its
// sections apart either. "data" and INIT are tables of the static
// initializers and of the libraries' thunks, .XPP and D3D_RW their variables.
constexpr std::array<std::string_view, 8> kAlphaNonCode = {".rdata", ".data", ".XBLD", ".tls", ".XPP", "D3D_RW", "data", "INIT"};

// Internal: parse failures unwind to Xbe::parse, which turns them into an
// std::unexpected. Keeps the many bounds checks below to one line each.
struct ParseError {
    std::string what;
};

[[noreturn]] void bad(std::string what) { throw ParseError{std::move(what)}; }

struct Reader {
    std::span<const uint8_t> d;
    uint32_t u32(size_t o) const {
        if (o + 4 > d.size()) bad(strf("read past end of file at offset %#zx", size_t(o)));
        uint32_t v;
        std::memcpy(&v, d.data() + o, 4);
        return v;
    }
    uint16_t u16(size_t o) const {
        if (o + 2 > d.size()) bad(strf("read past end of file at offset %#zx", size_t(o)));
        uint16_t v;
        std::memcpy(&v, d.data() + o, 2);
        return v;
    }
};

// UTF-16LE (with surrogate pairs) to UTF-8; stops at NUL or max_units.
std::string utf16le_to_utf8(std::span<const uint8_t> p, size_t max_units) {
    std::string out;
    const size_t units = std::min(max_units, p.size() / 2);
    auto unit = [&](size_t i) -> uint32_t { return uint32_t(p[2 * i]) | (uint32_t(p[2 * i + 1]) << 8); };
    for (size_t i = 0; i < units; ++i) {
        uint32_t c = unit(i);
        if (c == 0) break;
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units) {
            uint32_t lo = unit(i + 1);
            if (lo >= 0xDC00 && lo < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;  // unpaired surrogate
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | (c >> 6));
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | (c >> 12));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | (c >> 18));
            out += char(0x80 | ((c >> 12) & 0x3F));
            out += char(0x80 | ((c >> 6) & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }
    return out;
}

}  // namespace

std::expected<Xbe, std::string> Xbe::load(const std::string& path) {
    const auto data = read_xbe_file(existing_any_case(native_path(path)));
    if (!data) return std::unexpected(data.error());
    return parse(*data);
}

bool is_alpha_xbe(std::span<const uint8_t> file) {
    return file.size() >= 4 && file[0] == 'X' && file[1] == 'E' && !file[2] && !file[3];
}

std::expected<Xbe, std::string> Xbe::parse(std::span<const uint8_t> d) try {
    if (is_alpha_xbe(d)) return parse_alpha(d);
    Xbe x;
    Reader r{d};
    if (d.size() < 0x178 || std::memcmp(d.data(), "XBEH", 4) != 0) bad("not an XBE (bad magic)");

    x.base = r.u32(0x104);
    x.size_headers = r.u32(0x108);
    x.size_image = r.u32(0x10C);
    x.timestamp = r.u32(0x114);
    const uint32_t cert_addr = r.u32(0x118);
    const uint32_t num_sections = r.u32(0x11C);
    const uint32_t sect_addr = r.u32(0x120);
    x.init_flags = r.u32(0x124);
    const uint32_t ep_raw = r.u32(0x128);
    x.tls_addr = r.u32(0x12C);
    x.stack_commit = r.u32(0x130);
    x.heap_reserve = r.u32(0x134);
    x.heap_commit = r.u32(0x138);
    const uint32_t debug_path_addr = r.u32(0x14C);
    const uint32_t kt_raw = r.u32(0x158);
    const uint32_t num_libs = r.u32(0x160);
    const uint32_t libs_addr = r.u32(0x164);

    if (x.size_headers > d.size()) bad("header size exceeds file size");
    if (x.size_headers < 0x178) bad("headers are smaller than the fixed XBE header");
    if (x.size_image < x.size_headers) bad("declared image is smaller than its headers");
    if (x.size_image > 64u * 1024 * 1024) bad("declared image larger than 64 MB");
    // Exclusive range ends are uint32_t throughout the loader. An end of
    // exactly 4 GiB is unrepresentable too, even though the last byte fits.
    if (uint64_t(x.base) + x.size_headers >= 0x100000000ull) bad("headers wrap the address space");
    if (uint64_t(x.base) + x.size_image >= 0x100000000ull) bad("declared image wraps the address space");
    // Offset of a header-area pointer, checking that n bytes from it are inside the headers.
    auto hdr = [&](uint32_t va, uint64_t n = 1) -> size_t {
        if (va < x.base || uint64_t(va - x.base) + n > x.size_headers)
            bad(strf("header pointer %#x outside the header area", unsigned(va)));
        return va - x.base;
    };
    auto cstr = [&](uint32_t va) {
        size_t o = hdr(va);
        auto end = std::find(d.begin() + o, d.begin() + x.size_headers, uint8_t(0));
        if (end == d.begin() + x.size_headers) bad("unterminated header string");
        return std::string(d.begin() + o, end);
    };

    if (num_sections == 0 || num_sections > 256) bad("implausible section count");
    const size_t sect_off = hdr(sect_addr, uint64_t(num_sections) * 56);
    for (uint32_t i = 0; i < num_sections; ++i) {
        size_t o = sect_off + size_t(i) * 56;
        XbeSection s;
        s.flags = r.u32(o + 0);
        s.va = r.u32(o + 4);
        s.vsize = r.u32(o + 8);
        s.raw = r.u32(o + 12);
        s.rsize = r.u32(o + 16);
        s.name = cstr(r.u32(o + 20));
        if (s.name.empty()) bad("empty section name");
        if (uint64_t(s.raw) + s.rsize > d.size()) bad("section " + s.name + " extends past end of file");
        if (s.rsize > s.vsize) bad("section " + s.name + " raw size exceeds virtual size");
        if (s.va < x.base) bad("section " + s.name + " lies below the image base");
        if (uint64_t(s.va) + s.vsize >= 0x100000000ull) bad("section " + s.name + " wraps the address space");
        if (uint64_t(s.va - x.base) + s.vsize > x.size_image) bad("section " + s.name + " exceeds the declared image");
        if (s.vsize && s.va - x.base < x.size_headers) bad("section " + s.name + " overlaps the headers");
        for (const auto& previous : x.sections)
            if (s.vsize && previous.vsize && s.va < previous.end() && previous.va < s.end())
                bad("overlapping virtual sections");
        s.code = !std::ranges::contains(kNonCode, std::string_view(s.name));
        x.sections.push_back(std::move(s));
    }

    // Retail vs debug: whichever key puts the entry point inside an executable section.
    for (auto [kind, epk, ktk] : {std::tuple{"retail", kRetailEntryKey, kRetailThunkKey},
                                  std::tuple{"debug", kDebugEntryKey, kDebugThunkKey}}) {
        const uint32_t ep = ep_raw ^ epk;
        if (std::ranges::any_of(x.sections, [&](const XbeSection& s) {
                return s.code && s.executable() && ep >= s.va && ep < s.file_end();
            })) {
            x.kind = kind;
            x.entry = ep;
            x.kthunk = kt_raw ^ ktk;
            break;
        }
    }
    if (x.kind.empty()) bad("entry point does not decode with the retail or debug key");

    if (debug_path_addr) x.debug_path = cstr(debug_path_addr);

    {
        const size_t o = hdr(cert_addr, 0xB0);
        const uint32_t certificate_size = r.u32(o);
        if (certificate_size < 0xB0) bad("certificate is too short");
        hdr(cert_addr, certificate_size);
        x.cert.title_id = r.u32(o + 0x08);
        x.cert.title_name = utf16le_to_utf8(d.subspan(o + 0x0C, 80), 40);
        x.cert.allowed_media = r.u32(o + 0x9C);
        x.cert.region = r.u32(o + 0xA0);
        x.cert.ratings = r.u32(o + 0xA4);
        x.cert.disk_number = r.u32(o + 0xA8);
        x.cert.version = r.u32(o + 0xAC);
    }

    if (num_libs > 1024) bad("implausible library count");
    const size_t libs_off = num_libs ? hdr(libs_addr, uint64_t(num_libs) * 16) : 0;
    for (uint32_t i = 0; i < num_libs; ++i) {
        const size_t p = libs_off + size_t(i) * 16;
        XbeLibrary l;
        auto nend = std::find(d.begin() + p, d.begin() + p + 8, uint8_t(0));
        l.name.assign(d.begin() + p, nend);
        l.major = r.u16(p + 8);
        l.minor = r.u16(p + 10);
        l.build = r.u16(p + 12);
        const uint16_t fl = r.u16(p + 14);
        l.qfe = fl & 0x1FFF;
        l.approved = (fl >> 13) & 3;
        l.debug = fl >> 15;
        x.libraries.push_back(std::move(l));
    }

    // Flat image: headers + every section's file-backed bytes, BSS zero.
    uint32_t end = x.base + x.size_headers;
    for (auto& s : x.sections) end = std::max(end, s.end());
    if (end - x.base > 64u * 1024 * 1024) bad("image larger than 64 MB");
    x.image_.assign(end - x.base, 0);
    std::memcpy(x.image_.data(), d.data(), x.size_headers);
    for (auto& s : x.sections) std::memcpy(x.image_.data() + (s.va - x.base), d.data() + s.raw, s.rsize);
    x.index_code_sections();

    // A zero in an unmapped gap or a BSS tail cannot terminate the table.
    if (x.kthunk % 4 != 0) bad("misaligned kernel thunk table");
    uint32_t thunk_end = 0;
    const uint32_t header_end = x.base + x.size_headers;
    if (x.kthunk >= x.base && x.kthunk < header_end) thunk_end = header_end;
    else if (const auto* section = x.section_at(x.kthunk)) thunk_end = section->file_end();
    for (uint32_t a = x.kthunk;; a += 4) {
        if (a >= thunk_end || thunk_end - a < 4) bad("kernel thunk table exceeds its file-backed area");
        const uint32_t v = x.u32(a);
        if (v == 0) break;
        if (!(v & 0x80000000u)) bad("kernel thunk entry without the ordinal flag");
        const uint32_t ordinal = v & 0x7FFFFFFF;
        if (!ordinal) bad("kernel thunk entry uses ordinal zero");
        x.kernel_imports.push_back(ordinal);
        if (x.kernel_imports.size() > 400) bad("kernel thunk table not terminated");
    }
    return x;
} catch (const ParseError& e) {
    return std::unexpected(e.what);
}

// The executable of the alpha development kits (XDK 3521, May 2001), read from
// the one copy at hand (docs/xbe-analysis.md, "The E3 2001 demo"): magic
// "XE", one page of headers, then the image as it lies in memory. The fixed
// header is followed by tables whose lengths it holds, one after another:
//   0x98  the sections, 0x20 bytes each: name[8], address, size, 0x10000,
//         and the first, second and last page it touches
//         a SHA-1 digest a section (of its size and bytes, as a retail one)
//         the kernel imports, 16 bytes each: 1, the thunk's offset in the image, ordinal, 0
//         the names: the program's and the kernel's
//         the certificate ("XC": the title and its publisher; no title ID)
//         and its signature
// Nothing in it is encrypted, and a section holds all its bytes (no BSS).
// A file is untrusted: every length and address is checked before it's used.
Xbe Xbe::parse_alpha(std::span<const uint8_t> d) {
    constexpr uint32_t kPage = 0x1000, kFixed = 0x98, kSectionBytes = 0x20, kDigestBytes = 20, kImportBytes = 16;
    Xbe x;
    const Reader r{d};
    if (d.size() < kFixed) bad("headers are smaller than the fixed alpha XBE header");
    x.kind = "alpha";
    x.base = r.u32(0x04);
    const uint32_t image_base = r.u32(0x08), header_pages = r.u32(0x0C), image_pages = r.u32(0x10);
    x.timestamp = r.u32(0x1C);
    x.init_flags = r.u32(0x2C);
    x.stack_commit = r.u32(0x40);
    x.heap_reserve = r.u32(0x44);
    x.heap_commit = r.u32(0x48);
    x.tls_addr = r.u32(0x4C);
    const uint32_t num_sections = r.u16(0x52), num_digests = r.u16(0x54), num_imports = r.u16(0x56);
    const uint32_t names_bytes = r.u16(0x58), cert_bytes = r.u16(0x5A);

    constexpr uint32_t kMaxPages = 64u * 1024 * 1024 / kPage;
    if (!header_pages || header_pages > kMaxPages || !image_pages || image_pages > kMaxPages) bad("implausible page counts");
    x.size_headers = header_pages * kPage;
    if (x.size_headers > d.size()) bad("header size exceeds file size");
    if (x.base % kPage || image_base % kPage) bad("misaligned image base");
    if (image_base < x.base || image_base - x.base < x.size_headers) bad("the image overlaps the headers");
    const uint64_t end = uint64_t(image_base) + uint64_t(image_pages) * kPage;
    if (end >= 0x100000000ull) bad("declared image wraps the address space");
    if (end - x.base > 64u * 1024 * 1024) bad("declared image larger than 64 MB");
    x.size_image = uint32_t(end - x.base);

    if (num_sections == 0 || num_sections > 256) bad("implausible section count");
    if (num_digests != num_sections) bad("the section digests don't match the sections");
    const size_t imports_off = kFixed + size_t(num_sections) * kSectionBytes + size_t(num_digests) * kDigestBytes;
    const size_t names_off = imports_off + size_t(num_imports) * kImportBytes;
    const size_t cert_off = names_off + names_bytes;
    if (cert_off + cert_bytes > x.size_headers) bad("the header's tables exceed the headers");

    // An address in the image is at the same distance past the headers in the file.
    const uint64_t in_file = d.size() - x.size_headers;
    for (uint32_t i = 0; i < num_sections; ++i) {
        const size_t o = kFixed + size_t(i) * kSectionBytes;
        XbeSection s;
        s.name.assign(d.begin() + o, std::find(d.begin() + o, d.begin() + o + 8, uint8_t(0)));
        s.va = r.u32(o + 8);
        s.vsize = s.rsize = r.u32(o + 12);
        if (s.name.empty()) bad("empty section name");
        if (s.va < image_base) bad("section " + s.name + " lies below the image base");
        if (uint64_t(s.va) + s.vsize > end) bad("section " + s.name + " exceeds the declared image");
        if (uint64_t(s.va - image_base) + s.rsize > in_file) bad("section " + s.name + " extends past end of file");
        s.raw = x.size_headers + (s.va - image_base);
        for (const auto& previous : x.sections)
            if (s.vsize && previous.vsize && s.va < previous.end() && previous.va < s.end()) bad("overlapping virtual sections");
        s.code = !std::ranges::contains(kAlphaNonCode, std::string_view(s.name));
        // The format has no permissions (each record holds the same 0x10000):
        // the constants are told by their section's name, as the linker's.
        s.flags = 2u | (s.code ? 4u : 0u) | (s.code || s.name == ".rdata" ? 0u : 1u);
        x.sections.push_back(std::move(s));
    }

    const uint32_t entry = r.u32(0x64);
    if (entry >= end - image_base) bad("the entry point is outside the image");
    x.entry = image_base + entry;
    if (!std::ranges::any_of(x.sections, [&](const XbeSection& s) { return s.code && x.entry >= s.va && x.entry < s.file_end(); }))
        bad("the entry point isn't in a code section");

    // The certificate: its title is all of it that is filled in.
    if (cert_bytes >= 0x58 + 80 && d[cert_off] == 'X' && d[cert_off + 1] == 'C') x.cert.title_name = utf16le_to_utf8(d.subspan(cert_off + 0x58, 80), 40);

    x.image_.assign(x.size_image, 0);
    std::memcpy(x.image_.data(), d.data(), x.size_headers);
    for (const auto& s : x.sections) std::memcpy(x.image_.data() + (s.va - x.base), d.data() + s.raw, s.rsize);
    x.index_code_sections();

    // The libraries, in a section of their own.
    for (const auto& s : x.sections) {
        if (s.name != ".XBLD") continue;
        for (uint32_t a = s.va; s.end() - a >= 16; a += 16) {
            const auto* p = x.image_.data() + (a - x.base);
            if (!p[0]) break;
            XbeLibrary l;
            l.name.assign(p, std::find(p, p + 8, uint8_t(0)));
            const Reader words{std::span<const uint8_t>(p + 8, 8)};
            l.major = words.u16(0), l.minor = words.u16(2), l.build = words.u16(4), l.qfe = words.u16(6);
            x.libraries.push_back(std::move(l));
        }
    }

    // The thunks: one table, which the import records walk in order.
    if (!num_imports || num_imports > 400) bad("implausible kernel import count");
    for (uint32_t i = 0; i < num_imports; ++i) {
        const size_t o = imports_off + size_t(i) * kImportBytes;
        const uint32_t offset = r.u32(o + 4), ordinal = r.u32(o + 8);
        if (offset >= end - image_base) bad("kernel thunk outside the image");
        const uint32_t va = image_base + offset;
        if (!i) {
            if (va % 4) bad("misaligned kernel thunk table");
            x.kthunk = va;
        }
        if (va != x.kthunk + 4 * i) bad("the kernel imports aren't one table");
        const XbeSection* section = x.section_at(va);
        if (!section || section->file_end() - va < 4) bad("kernel thunk table exceeds its file-backed area");
        if (!ordinal || ordinal >= kAlphaOrdinalLimit || x.u32(va) != (0x80000000u | ordinal)) bad("a kernel thunk doesn't match its import");
        const uint32_t released = release_ordinal(ordinal);
        x.kernel_imports.push_back(released);
        for (uint32_t k = 0; k < 4; ++k) x.image_[va - x.base + k] = uint8_t((0x80000000u | released) >> (8 * k));
    }
    return x;
}

void Xbe::index_code_sections() {
    code_index_.clear();
    for (size_t i = 0; i < sections.size(); ++i)
        if (sections[i].code && sections[i].rsize) code_index_.push_back(uint16_t(i));
    std::ranges::sort(code_index_, {}, [&](uint16_t i) { return sections[i].va; });
}

uint8_t Xbe::u8(uint32_t va) const {
    if (!mapped(va, 1)) throw XbeError(strf("u8 read outside the image at %#x", unsigned(va)));
    return image_[va - base];
}

uint32_t Xbe::u32(uint32_t va) const {
    if (!mapped(va, 4)) throw XbeError(strf("u32 read outside the image at %#x", unsigned(va)));
    uint32_t v;
    std::memcpy(&v, image_.data() + (va - base), 4);
    return v;
}

const XbeSection* Xbe::section_at(uint32_t va) const {
    for (auto& s : sections)
        if (s.contains(va)) return &s;
    return nullptr;
}

const XbeSection* Xbe::code_section_at(uint32_t va) const {
    // Last code section starting at or below va (code sections don't overlap).
    auto it = std::ranges::upper_bound(code_index_, va, {}, [&](uint16_t i) { return sections[i].va; });
    if (it == code_index_.begin()) return nullptr;
    const XbeSection& s = sections[*std::prev(it)];
    return va < s.file_end() ? &s : nullptr;
}

}  // namespace qilin
