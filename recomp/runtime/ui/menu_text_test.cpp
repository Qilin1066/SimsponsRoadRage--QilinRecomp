// The settings menu's words in five languages (menu_text.hpp): every phrase the code shows has a line in
// menu_phrases_shared.inc or menu_phrases.inc, its places match and the menu's font has its letters; what
// menu_phrases.inc has, the code says. A failure names the phrase. Run with the folder of the menu's
// sources, then the folders of the others whose messages it shows. (The menu layout test draws the pages.)
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>

#include "menu_keys.hpp"
#include "menu_text.hpp"
#include "menu_widgets.hpp"

namespace {
namespace text = qilin::text;
using text::kLanguages;
using text::kPhrases;
using text::Language;
constexpr text::Phrase kOwn[] = {
#include "menu_phrases.inc"
};
int g_failures = 0;
void fail(const std::string& what) {
    std::printf("FAIL %s\n", what.c_str());
    ++g_failures;
}
void check(bool ok, const char* what) {
    if (!ok) fail(what);
}

// A source's texts: each literal, those put together from pieces whole, with the line it begins on, the
// code before it, and whether only a desktop build has it.
struct Literal {
    std::string text, before;
    std::size_t line = 0;
    bool desktop = false;
};
std::vector<Literal> literals(const std::string& code) {
    std::vector<Literal> out;
    std::vector<std::pair<bool, bool>> conditions;  // of each #if around: its branch is the desktop's; its #else is
    std::string since;  // the code since the last literal, comments left out
    std::size_t line = 1;
    bool line_start = true;
    for (std::size_t i = 0; i < code.size();) {
        const char c = code[i];
        if (c == '\n') {
            ++line, line_start = true, ++i;
            since += ' ';
        } else if (line_start && c == '#') {
            const std::size_t end = std::min(code.find('\n', i), code.size());
            const std::string directive = code.substr(i, end - i);
            if (directive.starts_with("#if")) {
                const bool desktop = directive.find("!defined(QILIN_MENU_HANDHELD)") != std::string::npos || directive.find("_WIN32") != std::string::npos;
                conditions.emplace_back(desktop, directive.find(" defined(QILIN_MENU_HANDHELD)") != std::string::npos);
            } else if (directive.starts_with("#else") && !conditions.empty()) {
                conditions.back().first = conditions.back().second;
            } else if (directive.starts_with("#endif") && !conditions.empty()) {
                conditions.pop_back();
            }
            i = end;
        } else if (code.compare(i, 2, "//") == 0) {
            i = std::min(code.find('\n', i), code.size());
        } else if (c == '\'' ) {
            i += code[i + 1] == '\\' ? 4 : 3;
            since += "' '", line_start = false;
        } else if (c == '"') {
            std::string text;
            for (++i; i < code.size() && code[i] != '"'; ++i) {
                if (code[i] != '\\') {
                    text += code[i];
                    continue;
                }
                ++i;
                text += code[i] == 'n' ? '\n' : code[i];
            }
            ++i, line_start = false;
            if (!out.empty() && since.find_first_not_of(' ') == std::string::npos) {
                out.back().text += text;
            } else {
                Literal found{std::move(text), since, line, false};
                for (const auto& [desktop, otherwise] : conditions) found.desktop = found.desktop || desktop;
                out.push_back(std::move(found));
            }
            since.clear();
        } else {
            if (c != ' ' && c != '\t') line_start = false;
            since += c, ++i;
        }
    }
    return out;
}
std::string source(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), {});
    std::erase(text, '\r');
    if (text.empty()) fail("can't read " + path.string());
    return text;
}

// printf's places as the table has them: "Player %u" is "Player {0}", "100%%" is "100%".
std::string with_places(std::string_view format) {
    std::string out;
    int place = 0;
    for (std::size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%') {
            out += format[i];
        } else if (i + 1 < format.size() && format[i + 1] == '%') {
            out += '%', ++i;
        } else {
            const std::size_t end = format.find_first_of("cdfgsuxX", i);
            if (end == std::string_view::npos) return std::string(format);
            out += "{" + std::to_string(place++) + "}", i = end;
        }
    }
    return out;
}
std::multiset<std::string> places(std::string_view text) {
    std::multiset<std::string> out;
    for (std::size_t at = text::next_place(text, 0); at != std::string_view::npos; at = text::next_place(text, at + 3))
        out.insert(std::string(text.substr(at, 3)));
    return out;
}
// Whether a text has a word to translate, its places and a widget's name (##) left out.
bool has_words(std::string_view text) {
    int run = 0;
    text = text.substr(0, text.find("##"));
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        run = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ? run + 1 : 0;
        if (run == 2) return true;
    }
    return false;
}
// Whether every line and sentence of a message has a phrase.
bool covered(std::string_view text) {
    while (text.starts_with(' ') || text.starts_with('\n') || text.starts_with(". ")) text.remove_prefix(1);
    if (!has_words(text) || text::translate_one(Language::German, text, 0)) return true;
    for (const std::string_view end : {std::string_view("\n"), std::string_view(". "), std::string_view("? ")})
        if (const std::size_t at = text.find(end); at != std::string_view::npos)
            return covered(text.substr(0, at + (end == "\n" ? 0 : 1))) && covered(text.substr(at + end.size()));
    return false;
}
// Whether `piece` stands in a phrase beside a value: the code puts that message together from pieces.
// (With a value in it, its longest part.)
bool in_a_phrase(std::string_view words) {
    std::string_view piece = words;
    for (std::size_t from = 0, longest = 0; from <= words.size();) {
        const std::size_t at = text::next_place(words, from), end = at == std::string_view::npos ? words.size() : at;
        if (end - from > longest) longest = end - from, piece = words.substr(from, longest);
        if (at == std::string_view::npos) break;
        from = at + 3;
    }
    return piece.size() >= 5 && std::ranges::any_of(kPhrases, [&](const text::Phrase& phrase) {
        const std::string_view english = phrase.english;
        return text::next_place(english, 0) != std::string_view::npos && english.find(piece) != std::string_view::npos;
    });
}

// (A piece of several sentences: each.)
bool each_in_a_phrase(std::string_view words) {
    const std::size_t at = words.find(". ");
    if (at == std::string_view::npos) return in_a_phrase(words);
    return (covered(words.substr(0, at + 1)) || in_a_phrase(words.substr(0, at + 1))) && (covered(words.substr(at + 2)) || each_in_a_phrase(words.substr(at + 2)));
}

void test_table() {
    std::set<std::string_view> seen;
    ImFont* font = ImGui::GetFont();
    for (const text::Phrase& phrase : kPhrases) {
        if (!seen.insert(phrase.english).second) fail(std::string("twice in menu_phrases.inc: ") + phrase.english);
        for (std::size_t i = 0; i < phrase.other.size(); ++i) {
            const std::string where = std::string(kLanguages[i + 1].name) + ": " + phrase.english;
            const std::string_view words = phrase.other[i] ? phrase.other[i] : "";
            if (words.empty()) {
                fail("no translation, " + where);
                continue;
            }
            const auto kinds = [](std::string_view text) { return places(with_places(text)); };
            // (A slider's format keeps its %d, everything else has numbered places.)
            const bool format = std::string_view(phrase.english).find("%d") != std::string_view::npos;
            if (format ? kinds(words) != kinds(phrase.english) : places(words) != places(phrase.english)) fail("its places don't match, " + where);
            for (const char* at = words.data(); at < words.data() + words.size();) {
                unsigned letter = static_cast<unsigned char>(*at++);
                if (letter >= 0xC0) {
                    int more = letter >= 0xF0 ? 3 : letter >= 0xE0 ? 2 : 1;
                    letter &= 0x3Fu >> more;
                    for (; more && at < words.data() + words.size(); --more) letter = letter << 6 | (static_cast<unsigned char>(*at++) & 0x3Fu);
                }
                if (!font->IsGlyphInFont(static_cast<ImWchar>(letter))) fail("the menu's font has no U+" + std::to_string(letter) + " (decimal), " + where);
            }
        }
    }
    for (const auto& language : kLanguages)
        for (const char* at = language.name; *at; ++at)
            if (static_cast<unsigned char>(*at) > 0xC3) fail(std::string("a language's name beyond Latin-1: ") + language.name);
}

// The sources of `folder`, their texts one after another as the table has them.
std::string texts_of(const std::filesystem::path& folder) {
    std::string all;
    std::error_code ec;
    for (const auto& each : std::filesystem::recursive_directory_iterator(folder, ec)) {
        const std::string name = each.path().filename().string();
        if ((!name.ends_with(".cpp") && !name.ends_with(".hpp") && name != "menu_more.inc") || name == "menu_text.hpp") continue;
        for (const Literal& literal : literals(source(each.path()))) all += with_places(literal.text) + "\n";
    }
    return all;
}

void test_code(const std::filesystem::path& folder, const std::vector<std::filesystem::path>& others) {
    // What of the menus' texts nobody reads on screen: files' names, ImGui's names, a report's text (it
    // stays English).
    const std::set<std::string_view> unseen = {
        "file://", "file:///", "%d ms", "screenshots", "pages", "page", "keys", "key", "SMAA", "FSR 1", "FSR 3",
        "Deutsch", "Franxc3xa7ais", "Espaxc3xb1ol", "Italiano", "\nSystem: ", "\nGraphics: ", "Window: ", ", full screen, ",
        " Hz\nDrawn at: ", "Settings not at their defaults:\n", ": through Windows' XInput\n", "textures/load", "gamecontrollerdb.txt", "mods", "  mods = ",
        "LT", "RT", "BACK", "START", "The Simpsons: Road Rage", "The Simpsons: Hit & Run", "(E3 2001 demo)", " QilinRecomp ",
        };
    std::string all = texts_of(folder);
    for (const std::filesystem::path& other : others) all += texts_of(other);
    std::size_t shown = 0;
    for (const char* name : {"menu.cpp", "menu_more.inc"}) {
        if (!std::filesystem::exists(folder / name)) continue;
        for (const Literal& each : literals(source(folder / name))) {
            const std::string_view before = each.before;
            const auto in = [&](const char* call) { return before.ends_with(call); };
            if (in("log(") || in("log_error(") || in("log_out(") || in("fprintf(stderr, ") || in("#include ") || in("load(") || unseen.contains(each.text)) continue;
            if (in("::ImGui::Text(") || each.text.starts_with("qilin_run: ")) continue;  // figures alone; the log's
            if (each.text.starts_with('.') && each.text.find(' ') == std::string::npos) continue;  // a file's ending
            if (each.text.starts_with('/') && each.text.find(' ') == std::string::npos) continue;
            if (!has_words(with_places(each.text))) continue;
            ++shown;
            const std::string_view words = std::string_view(each.text).substr(0, each.text.find("##"));
            if (!covered(words) && !covered(with_places(words)) && !each_in_a_phrase(with_places(words)))
                fail(std::string("no phrase for ") + name + " line " + std::to_string(each.line) + ": " + with_places(words));
        }
    }
    check(shown > 130, "the menu's texts are found");
    // A phrase of this project's own that the code no longer says: the longest piece between its places.
    // (A message made from pieces has them apart in the source: 14 letters in a row are enough.)
    for (const text::Phrase& phrase : kOwn) {
        const std::string_view english = phrase.english;
        std::string_view longest;
        for (std::size_t from = 0; from <= english.size();) {
            const std::size_t at = text::next_place(english, from);
            const std::string_view piece = english.substr(from, at == std::string_view::npos ? at : at - from);
            if (piece.size() > longest.size()) longest = piece;
            if (at == std::string_view::npos) break;
            from = at + 3;
        }
        bool said = all.find(longest) != std::string::npos;
        for (std::size_t from = 0; !said && from + 14 <= longest.size(); ++from) said = all.find(longest.substr(from, 14)) != std::string::npos;
        if (!said) fail(std::string("in menu_phrases.inc but no longer in the code: ") + phrase.english);
    }
}

// Whole messages as they are shown.
void test_messages() {
    const auto is = [](const char* english, const char* want) {
        const std::string got = text::translate(Language::German, english);
        if (got != want) fail(std::string("\"") + got + "\" should be \"" + want + "\"");
    };
    using text::language_of;
    check(language_of("de_AT") == Language::German && language_of("es-419") == Language::Spanish && !language_of("ja") && !language_of("den"), "language_of");
    check(text::translate(Language::English, "Close") == "Close", "English is left as it is");
    // (ImGui shows a label up to its first ##.)
    check(qilin::widgets::named("#").starts_with("# ##"), "a key called # has its name on its button");
    is("Screenshot: screenshots/1.png in the data folder.", "Bildschirmfoto: screenshots/1.png im Datenordner.");
    is("Left Shift presses both A and B (choose it under one of them to remove it there).", "Left Shift drückt A und B zugleich (zum Entfernen dort auswählen).");
    is("Start now has Left stick up.", "Start hat jetzt Linker Stick oben.");
    is("FSR 3 is off: this graphics card can't run it.", "FSR 3 ist aus: Diese Grafikkarte kann es nicht.");
    is("In use: 1280x960. The graphics card has too little free memory for 2560x1920.", "In Benutzung: 1280x960. Der Grafikkarte fehlt freier Speicher für 2560x1920.");
    is("%d (left)", "%d (links)");
    is("a.dat and b.dat can't be saved: another program (a virus scanner, a cloud folder or a backup, say) is using them.\n"
       "The saves from before are kept. Close that program and save again.",
       "a.dat and b.dat lassen sich nicht speichern: Ein anderes Programm (etwa Virenscanner, Cloud-Ordner oder Sicherung) benutzt sie.\n"
       "Die vorigen Spielstände bleiben. Schließe das Programm und speichere noch einmal.");
    // The boxes before the game's window, and as the game stops: a folder's path with dots, a driver's word and its hint.
    is("The Simpsons: Road Rage is already running with the data folder C:\\Games v1.2\\rr. Close it first: two copies would write over each other's saves and settings.",
       "The Simpsons: Road Rage l\xC3\xA4uft schon mit dem Datenordner C:\\Games v1.2\\rr. Schlie\xC3\x9F" "e es zuerst: Zwei Kopien w\xC3\xBCrden sich gegenseitig die Spielst\xC3\xA4nde und Einstellungen \xC3\xBC" "berschreiben.");
    is("Nothing can be saved: the data folder D:\\rr is on a disk with no free space. Free some, or progress in this session is lost.",
       "Nichts kann gespeichert werden: Der Datenordner D:\\rr liegt auf einem vollen Laufwerk. Schaffe Platz, sonst geht der Fortschritt dieser Sitzung verloren.");
    is("The graphics driver failed: Vulkan: vkCreateDevice failed: VK_ERROR_INITIALIZATION_FAILED (-3); update the graphics driver",
       "Der Grafiktreiber hat versagt: Vulkan: vkCreateDevice failed: VK_ERROR_INITIALIZATION_FAILED (-3); aktualisiere den Grafiktreiber");
    is("The game stopped at 00012345: no such call", "Das Spiel hat bei 00012345 angehalten: no such call");
    is("This save is damaged, so the game can't load it.\nEarlier states of your saves are kept: settings menu, \"At the next start\".",
       "Dieser Spielstand ist besch\xC3\xA4" "digt, das Spiel kann ihn nicht laden.\nFr\xC3\xBChere St\xC3\xA4nde sind aufgehoben: Einstellungsmen\xC3\xBC, \"Beim n\xC3\xA4" "chsten Start\".");
    is("This save comes from an Xbox. The game takes it; save again to make it this computer's own.",
       "Dieser Spielstand kommt von einer Xbox. Das Spiel nimmt ihn an; speichere noch einmal, dann geh\xC3\xB6rt er zu diesem Computer.");
    is("\"Maggie\" was cut off as the game ended the last time. Its last whole state is back.", "\"Maggie\" wurde beim letzten Ende des Spiels abgeschnitten. Der letzte ganze Stand ist wieder da.");
    is("Maggie is back as it was until 2026-12-22 14:25.", "Maggie ist wieder wie bis 2026-12-22 14:25.");
    is("Paused: the computer slept.", "Angehalten: Der Computer war im Ruhezustand.");
}

// The keys' names (menu_keys.inc): each in every language, with letters the menu's font has.
void test_key_names() {
    using text::key_words;
    for (const text::Phrase& key : text::kKeyWords)
        for (const char* other : key.other) {
            if (!*other) fail(std::string("a key without its name: ") + key.english);
            for (const char* at = other; *at; ++at)
                if (static_cast<unsigned char>(*at) > 0xC3) fail(std::string("a key's name beyond Latin-1: ") + other);
        }
    check(key_words(Language::German, "Space") == "Leertaste" && key_words(Language::Italian, "Keypad 8") == "Tast. num. 8", "keys' names in a language");
    check(key_words(Language::French, "W") == "W" && key_words(Language::English, "Space") == "Space", "keys' names left as they are");
    // (In a message the name is a value already in the language: it stays as it is.)
    check(text::translate(Language::German, "Leertaste moved here from Start.") == "Leertaste ist jetzt hier statt bei Start.", "a key's name in a message");
}

// The names on the player's controller stand in for an Xbox 360 pad's (pad_words.hpp).
void test_button_names() {
    namespace say = qilin::text;
    static constexpr say::ButtonWords kPad{"Create + Options", {"Cross", nullptr, nullptr, nullptr}};
    const Language before = say::g_language.exchange(Language::English);
    say::g_buttons = &kPad;
    check(say::say("(controller: Back + Start)") == "(controller: Create + Options)", "a controller's own Back and Start");
    check(say::say("Pad A") == "Pad Cross" && say::say("Pad B") == "Pad B" && say::say("Pad Back") == "Pad Back", "a controller's own letters");
    say::g_language = Language::German;
    check(say::say("Pad A") == "Pad Kreuz", "a controller's own letters in German");
    say::g_buttons = nullptr;
    check(say::say("Back + Start") == "Back + Start", "an Xbox 360 pad's names");
    say::g_language = before;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: %s <the menu's sources> [other sources...]\n", argv[0]);
        return 2;
    }
    // The menu's font and style as Menu's scale_style has them, with nothing drawn.
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr, io.LogFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(640, 360);
    ImGuiStyle style;
    style.ScaleAllSizes(1.25f);
    style.FontScaleMain = 1.25f;
    ImGui::GetStyle() = style;
    ImGui::NewFrame();
    const std::filesystem::path folder = argv[1];
    test_table();
    test_code(folder, {argv + 2, argv + argc});
    test_messages();
    test_key_names();
    test_button_names();
    ImGui::EndFrame();
    ImGui::DestroyContext();
    std::printf("%s: %zu phrases\n", g_failures ? "FAILED" : "ok", std::size(kPhrases));
    return g_failures ? 1 : 0;
}
