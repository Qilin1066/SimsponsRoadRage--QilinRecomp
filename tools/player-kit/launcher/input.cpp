// Checking the player's data (input.hpp).
#include "input.hpp"

#include <algorithm>
#include <system_error>

#include "hash.hpp"
#include "json.hpp"
#include "kit_text.hpp"
#include "platform.hpp"
#include "process.hpp"

namespace qilin::launcher {

namespace fs = std::filesystem;

bool input_name_ok(const Kit& kit, const fs::path& path) {
    if (kit.input_extensions.empty()) return true;
    std::string ext = show(path.extension());
    if (ext.starts_with('.')) ext.erase(0, 1);
    for (char& c : ext)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    for (const std::string& e : kit.input_extensions)
        if (e == ext) return true;
    return false;
}

InputCheck check_input(const Kit& kit, const fs::path& input) {
    InputCheck out;
    const auto fail = [&](std::string message) {
        out.ok = false;
        out.message = std::move(message);
        return out;
    };
    std::error_code ec;
    const fs::file_status status = fs::status(input, ec);
    if (ec || !fs::exists(status)) return fail("Can't find " + show(input) + ". Choose your " + kit.input_noun + " again.");
    if (fs::is_directory(status)) {
        if (kit.input == InputKind::File) return fail("That's a folder, not your " + kit.input_noun + ". " + kit.input_hint);
    } else {
        if (kit.input == InputKind::Folder) return fail("That's a file, not a folder. " + kit.input_hint);
        if (!fs::is_regular_file(status) || !input_name_ok(kit, input)) return fail("That's not your " + kit.input_noun + ". " + kit.input_hint);
    }

    // The recompiler's answer.
    const fs::path logs = kit.work / "logs";
    fs::create_directories(logs, ec);
    if (ec) return fail("Can't make the folder " + show(logs) + ": " + ec.message() + ".");
    const auto words = expand_command(kit, kit.identify, input);
    if (!words) return fail("The identify command in " + show(kit.game_file()) + " can't be used (" + words.error() + "). Unpack the download again.");
    Command c = tool(from_utf8(words->front()), {words->begin() + 1, words->end()}, kit.work, logs / "identify.json");
    if (c.exe.is_relative()) c.exe = kit.kit / c.exe;
    c.err = logs / "identify-errors.txt";
    const auto code = run(c);
    const std::string checking = "Checking " + kit.the_input() + " failed";
    if (!code) return fail(checking + ": the recompiler didn't start (" + code.error() + ").");
    const std::string text = read_file(c.out).value_or("");
    const std::size_t open = text.find('{'), close = text.rfind('}');
    auto doc = open != std::string::npos && close != std::string::npos && close > open
                   ? json::parse(std::string_view(text).substr(open, close - open + 1))
                   : std::expected<json::Value, std::string>(std::unexpected(std::string("no JSON")));
    const auto first_error = [&] {
        const std::string errors = tail(c.err, 3);
        return errors.empty() ? std::string() : ": " + std::string(trim(errors.substr(0, errors.find('\n'))));
    };
    if (!doc || !doc->is_object() || !doc->find("ok") || !doc->find("ok")->is_bool())
        return fail(checking + " (the recompiler gave no answer, " + describe_exit(*code) + ")" + first_error() + ".");
    out.title = std::string(doc->string_or("title", ""));
    out.id = std::string(doc->string_or("id", ""));
    out.version = std::string(doc->string_or("version", ""));
    out.message = std::string(doc->string_or("message", ""));
    const bool ok = doc->bool_or("ok", false);
    // Both must agree: a tool that says ok but fails (or the reverse) is broken.
    if (ok != (*code == 0) || (*code != 0 && *code != 2 && *code != 3))
        return fail(checking + " (the recompiler's answer and its " + describe_exit(*code) + " disagree)" + first_error() + ".");
    out.ok = ok;
    if (out.message.empty()) {
        if (ok) out.message = "This is " + (out.title.empty() ? kit.build : out.title) + ": the right " + kit.input_noun + ".";
        else if (*code == 3) out.message = "This isn't " + kit.the_input() + " this download needs: it is for " + kit.wanted() + ".";
        else out.message = "Can't read " + kit.the_input() + ". This download is for " + kit.wanted() + ".";
    }
    return out;
}

std::expected<fs::path, std::string> prepare_input(const Kit& kit, const fs::path& input) {
    if (!kit.extract_disc_images) return input;
    std::error_code ec;
    if (fs::is_directory(input, ec)) return input;
    const fs::path image = fs::canonical(input, ec);
    if (ec) return std::unexpected("Can't open the disc image " + show(input) + ": " + ec.message());

    // Include the source and its file metadata so replacing an image prepares it again.
    const auto image_key = [&]() -> std::optional<std::string> {
        std::error_code error;
        const auto size = fs::file_size(image, error);
        if (error) return std::nullopt;
        const auto time = fs::last_write_time(image, error);
        if (error) return std::nullopt;
        const auto ticks = static_cast<unsigned long long>(time.time_since_epoch().count());
        return sha256_hex(show(image) + '\n' + std::to_string(size) + '\n' + std::to_string(ticks));
    };
    const auto key = image_key();
    if (!key) return std::unexpected("Can't read the disc image " + show(image) + ".");
    const fs::path store = kit.work / "discs";
    fs::create_directories(store, ec);
    if (ec) return std::unexpected("Can't create the disc cache " + show(store) + ": " + ec.message());
    fs::path ready, stage;
    for (unsigned copy = 0;; ++copy) {
        const std::string name = copy ? *key + '-' + std::to_string(copy) : *key;
        ready = store / name;
        const bool exists = fs::exists(ready, ec);
        if (ec) return std::unexpected("Can't read the disc cache " + show(ready) + ": " + ec.message());
        if (exists) {
            const fs::path cached = ready / "disc";
            if (read_file(ready / "source.txt").value_or("") == *key && check_input(kit, cached).ok) return cached;
            continue;
        }
        stage = store / (name + ".extracting");
        if (fs::create_directory(stage, ec)) break;
        if (ec) return std::unexpected("Can't create the extraction folder " + show(stage) + ": " + ec.message());
        // An interrupted extraction may still own this name. Leave its files alone.
    }

    struct StagedDisc {
        fs::path path;
        ~StagedDisc() {
            if (path.empty()) return;
            std::error_code ignored;
            fs::remove_all(path, ignored);  // the unique directory this call created
        }
    } owned{stage};
    const fs::path extracted = stage / "disc";
    Command command = tool(kit.qilin(), {"extract", show(image), "--out", show(extracted)}, kit.work, kit.work / "extract.log");
    command.err = kit.work / "extract-errors.log";
    const auto code = run(command);
    if (!code) return std::unexpected("The disc extractor couldn't start: " + code.error());
    if (*code != 0) {
        const auto errors = tail(command.err, 3);
        return std::unexpected("Couldn't extract " + show(image.filename()) + ". " + errors + " See " + show(command.out) + ".");
    }
    if (image_key() != key) return std::unexpected("The disc image changed while it was being extracted. Choose it again.");
    const auto checked = check_input(kit, extracted);
    if (!checked.ok) return std::unexpected(checked.message);
    if (const auto receipt = write_file(stage / "source.txt", *key); !receipt) return std::unexpected(receipt.error());
    fs::rename(stage, ready, ec);
    if (ec) return std::unexpected("Can't publish the extracted disc at " + show(ready) + ": " + ec.message());
    owned.path.clear();
    return ready / "disc";
}

std::expected<std::vector<LibraryDisc>, std::string> scan_library(const Kit& default_kit, const fs::path& folder) {
    if (folder.empty()) return std::unexpected("Choose a folder to scan for discs.");
    std::error_code ec;
    const fs::path root = fs::absolute(folder, ec);
    if (ec) return std::unexpected("Can't open " + show(folder) + " (" + ec.message() + ").");
    const fs::path logs = default_kit.work / "logs";
    fs::create_directories(logs, ec);
    if (ec) return std::unexpected("Can't make " + show(logs) + " (" + ec.message() + ").");

    Command command = tool(default_kit.qilin(), {"library", show(root), "--json"}, default_kit.work, logs / "library.json");
    command.err = logs / "library-errors.txt";
    const auto code = run(command);
    if (!code) return std::unexpected("The disc scan couldn't start (" + code.error() + ").");
    const auto text = read_file(command.out);
    const auto answer = json::parse(text ? std::string_view(*text) : std::string_view{});
    if (*code != 0) {
        const std::string_view message = answer ? answer->string_or("message", "") : std::string_view{};
        if (!message.empty()) return std::unexpected(std::string(message));
        const std::string errors = tail(command.err, 1);
        if (!trim(errors).empty()) return std::unexpected(std::string(trim(errors)));
        return std::unexpected("Scanning the disc folder failed (" + describe_exit(*code) + ").");
    }

    const auto invalid = std::unexpected(std::string("The recompiler returned an invalid disc list. See ") + show(command.out) + ".");
    if (!answer || !answer->is_object()) return invalid;
    const json::Value* discs = answer->find("discs");
    const json::Value* message = answer->find("message");
    if (!discs || !discs->is_array() || !message || !message->is_string()) return invalid;

    std::vector<LibraryDisc> found;
    found.reserve(discs->items.size());
    for (const json::Value& disc : discs->items) {
        const std::string_view game = disc.string_or("game", "");
        const std::string_view name = disc.string_or("path", "");
        if (game.empty() || !std::ranges::all_of(game, [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
            }) || name.empty() || name.find('\0') != std::string_view::npos)
            return invalid;
        fs::path path = from_utf8(name);
        if (!path.is_absolute()) return invalid;
        found.push_back({std::string(game), std::move(path)});
    }
    return found;
}

}  // namespace qilin::launcher
