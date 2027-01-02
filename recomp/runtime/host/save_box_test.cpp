// The saves taken out, put in and put back (save_box.hpp), and a console's told from a damaged one (console_save.hpp).
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#include "console_save.hpp"
#include "file_store.hpp"
#include "held_save.hpp"
#include "path.hpp"
#include "save_box.hpp"

namespace fs = std::filesystem;
namespace box = qilin::host::save_box;
namespace cs = qilin::host::console_save;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAILED: %s\n", what), ++g_failures;
}
static std::string read(const fs::path& p) {
    std::string s;
    return qilin::platform::read_file(p, s) ? s : "(none)";
}
static void write(const fs::path& p, std::string_view bytes) {
    fs::create_directories(p.parent_path());
    check(qilin::platform::atomic_write(p, bytes), "a test file is written");
}
static std::string meta(std::u16string_view name) {
    std::string out = "\xFF\xFE";
    for (const char16_t c : std::u16string(u"Name=") + std::u16string(name) + u"\r\n") out += char(c & 0xFF), out += char(c >> 8);
    return out;
}

// A .zip as Explorer packs one: deflate, here in one block of fixed codes, its literals alone.
static std::string deflated(std::string_view text) {
    std::string out;
    uint32_t hold = 0, held = 0;
    const auto put = [&](uint32_t bits, uint32_t n) {
        hold |= bits << held, held += n;
        while (held >= 8) out += char(hold & 0xFF), hold >>= 8, held -= 8;
    };
    const auto code = [&](uint32_t v, uint32_t n) {  // (codes come from their highest bit on)
        for (uint32_t k = n; k-- > 0;) put(v >> k & 1, 1);
    };
    put(1, 1), put(1, 2);
    for (const char ch : text) {
        const uint32_t b = uint8_t(ch);
        b < 144 ? code(0x30 + b, 8) : code(0x190 + b - 144, 9);
    }
    code(0, 7);
    if (held) put(0, 8 - held);
    return out;
}
static std::string recompressed(std::string zip, std::string_view body) {  // the one file's body, deflated
    const std::string packed = deflated(body);
    const size_t at = zip.find(body), directory = zip.find("PK\1\2"), end = zip.find("PK\5\6");
    const auto set32 = [&](size_t where, size_t v) { for (size_t k = 0; k < 4; ++k) zip[where + k] = char(v >> (8 * k) & 0xFF); };
    zip[8] = 8, zip[directory + 10] = 8;
    set32(18, packed.size()), set32(directory + 20, packed.size());
    set32(end + 16, directory - body.size() + packed.size());
    return zip.replace(at, body.size(), packed);
}

static void test_console_saves() {
    std::array<uint8_t, cs::kData> data{};
    const auto set = [&](size_t at, uint32_t v) { std::memcpy(data.data() + at, &v, 4); };
    cs::Signature own{}, other{};
    for (size_t k = 0; k < 10; ++k) std::memcpy(data.data() + 4 * k, "HOM", 4), set(0x28 + 4 * k, uint32_t(10000 - 1000 * k));
    check(cs::judge(other, data, &own) == cs::Kind::Damaged, "a save without a signature is damaged");
    check(cs::judge(own, data, &other) == cs::Kind::Own, "a save of this runtime's is its own");
    other.fill(0x5A);
    check(cs::judge(other, data, &own) == cs::Kind::Console, "scores signed by a console are taken");
    data[0x120] = 1;
    check(cs::judge(other, data, &own) == cs::Kind::Damaged, "something past the scores is damage");
    data[0x120] = 0, set(0x2C, 99999);
    check(cs::judge(other, data, &own) == cs::Kind::Damaged, "scores out of their order are damage");
    data.fill(0);
    std::memcpy(data.data() + 4, "LIS", 4);
    data[8] = data[12] = 1, set(0x1C, 3), set(0x20, 4), set(0x28, 1234);
    check(cs::judge(other, data, &own) == cs::Kind::Console, "Mission Mode's progress signed by a console is taken");
    set(0x1C, 7);
    check(cs::judge(other, data, &own) == cs::Kind::Damaged, "a seventh starting place is damage");
    data.fill(0xFF);
    check(cs::judge(other, data, &own) == cs::Kind::Damaged, "a save full of ones is damaged");

    qilin::saves::UnreadSaves said;
    said.say_of_save("This save is damaged, so the game can't load it.");
    check(said.take_note() == "This save is damaged, so the game can't load it." && said.take_note().empty(), "what a save is, is told once");
}

static void test_box(const fs::path& top) {
    const fs::path data = top / "one", save = data / "partition1" / "UDATA" / "45410013" / "000000000041";
    std::string why;
    write(save / "A.SAV", "the first"), write(save / "SaveMeta.xbx", meta(u"Maggie")), write(data / "partition1/UDATA/45410013/TitleMeta.xbx", "title");
    write(data / "partition1/UDATA/99990001/000000000001/B.SAV", "another game's");
    std::vector<box::File> files;
    check(box::collect(data / "partition1", files, &why) && files.size() == 3, "the title's own files are found");
    const auto saves = box::list(files);
    check(saves.size() == 1 && saves[0].name == "Maggie" && saves[0].trouble.empty(), "a save is listed by its name");

    using What = box::Command::What;
    const fs::path zip = top / "to take along.zip", two = top / "two";
    check(box::run({What::Export, qilin::utf8_path(zip)}, data) == 0 && fs::exists(zip), "the saves go into a .zip");
    check(box::run({What::Export, qilin::utf8_path(zip)}, data) == 1, "a file there already is never written over");
    check(box::run({What::Import, qilin::utf8_path(zip)}, two) == 0, "another computer takes it");
    const fs::path there = two / "partition1" / "UDATA" / "45410013" / "000000000041" / "A.SAV";
    check(read(there) == "the first" && !fs::exists(two / "partition1/UDATA/99990001"), "with this game's saves, and no others");

    write(there, "the second");
    check(box::run({What::Import, qilin::utf8_path(zip)}, two) == 0 && read(there) == "the first", "taken in again, it goes over the save there");
    check(box::run({What::Restore, "1"}, two) == 0 && read(there) == "the second", "which is kept, and goes back");
    check(box::run({What::Restore, "77"}, two) == 1 && box::run({What::Import, qilin::utf8_path(top / "nothing")}, two) == 1, "no such backup or file");
    check(box::run({What::List, ""}, two) == 0, "they are listed");

    // A folder copied from a console: the title's, by itself.
    const fs::path copied = top / "usb" / "45410013", three = top / "three";
    write(copied / "0000000000AA" / "A.SAV", "from an Xbox");
    check(box::run({What::Import, qilin::utf8_path(copied.parent_path())}, three) == 1, "a folder that holds no UDATA isn't guessed at");
    const std::string bare = box::pack({{"45410013/0000000000AA/A.SAV", "from an Xbox", 0}});
    auto got = box::unpack(bare, &why);
    check(got && got->size() == 1 && (*got)[0].name == "UDATA/45410013/0000000000AA/A.SAV", "the title's folder alone is the saves'");
    got = box::unpack(recompressed(bare, "from an Xbox"), &why);
    check(got && (*got)[0].bytes == "from an Xbox", "a compressed .zip is read");
    std::string broken = recompressed(bare, "from an Xbox");
    broken[30 + 27 + 3] = char(broken[30 + 27 + 3] ^ 0x10);
    check(!box::unpack(broken, &why) && why.contains("damaged"), "a damaged one isn't");
    check(!box::unpack(box::pack({{"../UDATA/45410013/../x/A.SAV", "out", 0}}), &why), "nor a name that leaves the folder");

    // One start, one backup, but only where something changed.
    check(box::back_up_at_start(data).empty() && box::backups(box::backup_folder(data)).size() == 1, "a start backs the saves up");
    check(box::back_up_at_start(data).empty() && box::backups(box::backup_folder(data)).size() == 1, "the same saves aren't backed up twice");
    write(save / "A.SAV", "changed");
    check(box::back_up_at_start(data).empty() && box::backups(box::backup_folder(data)).size() == 2, "changed ones are");
    check(box::back_up_at_start(top / "never played").empty() && !fs::exists(top / "never played"), "no saves, no folder");

    write(save / "A.SAV", std::string(512, '\0'));
    check(box::collect(data / "partition1", files, &why) && box::list(files)[0].trouble == "A.SAV is empty", "an emptied save is told");
}

int main() {
    const fs::path top = fs::temp_directory_path() / ("qilin-save-box-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    box::set_title(0x45410013u, "road-rage");
    test_console_saves();
    try {
        test_box(top);
    } catch (const std::exception& e) {
        check(false, e.what());
    }
    std::error_code ec;
    fs::remove_all(top, ec);
    if (!g_failures) std::puts("save box: all checks passed");
    return g_failures ? 1 : 0;
}
