// Input-boundary regressions. Included after the synthetic XBE/XISO builders.
void test_input_hardening() {
    const auto rejects = [](size_t offset, uint32_t value, std::string_view reason) {
        auto bytes = make_xbe();
        put32(bytes, offset, value);
        const auto result = Xbe::parse(bytes);
        CHECK(!result && result.error().contains(reason));
    };
    rejects(0x108, 0x100, "fixed XBE header");
    rejects(0x10C, 0x800, "smaller than its headers");
    rejects(0x10C, 65u << 20, "64 MB");
    rejects(0x10C, 0x2000, "declared image");
    rejects(0x204, kBase + 0x800, "overlaps the headers");
    rejects(0x23C, 0x11200, "overlapping virtual sections");
    rejects(0x400, 0x20, "certificate is too short");
    rejects(0x400, 0x1000, "header pointer");
    {
        auto bytes = make_xbe();
        bytes[0x300] = 0;
        CHECK(!Xbe::parse(bytes));
        bytes = make_xbe();
        std::fill(bytes.begin() + 0x300, bytes.begin() + 0x1000, uint8_t('x'));
        const auto result = Xbe::parse(bytes);
        CHECK(!result && result.error().contains("unterminated"));
    }

    CHECK(!Xiso::open(Xiso::ReadFn{}, 100000));
    const auto malformed_disc = [](auto change, std::string_view reason) {
        auto bytes = make_disc();
        change(bytes);
        const auto result = Xiso::open(reader(bytes), bytes.size());
        CHECK(!result && result.error().contains(reason));
    };
    malformed_disc([](auto& d) { put32(d, 33 * 2048 + 32 + 4, 33); }, "directory cycle");
    malformed_disc([](auto& d) { d[33 * 2048] = 1; }, "overlapping directory entries");
    malformed_disc([](auto& d) { d[33 * 2048 + 14] = 0; }, "control character");
    malformed_disc([](auto& d) { d[33 * 2048 + 14] = 1; }, "control character");
    malformed_disc([](auto& d) {
        d[33 * 2048 + 32 + 13] = 11;
        std::memcpy(d.data() + 33 * 2048 + 32 + 14, "DEFAULT.XBE", 11);
    }, "duplicate file name");
    const auto bytes = make_disc();
    const auto disc = Xiso::open(reader(bytes), bytes.size());
    CHECK(disc.has_value());
    if (!disc) return;
    CHECK(!disc->read({"oversized", uint64_t(bytes.size() - 1), UINT32_MAX, false}));
    CHECK(!Xiso{}.read({"missing-reader", 0, 1, false}));
    std::ostringstream output;
    std::array<uint8_t, 16> buffer{};
    CHECK(!disc->copy({"empty-outside", uint64_t(bytes.size() + 1), 0, false}, output, buffer));
    {
        // Reused sibling tables are allowed, but their total expanded entry
        // count must still be bounded (not just each table separately).
        auto image = make_disc();
        image.resize(85 * 2048);
        put32(image, 32 * 2048 + 24, 512 * 32);
        std::vector<std::pair<uint32_t, DiscEntry>> root, children;
        for (uint32_t i = 0; i < 512; ++i)
            root.push_back({i * 32, {"d" + std::to_string(i), 0, uint16_t(i == 511 ? 0 : (i + 1) * 8), 50, 2048 * 32, 0x10}});
        for (uint32_t i = 0; i < 2048; ++i)
            children.push_back({i * 32, {"f" + std::to_string(i), 0, uint16_t(i == 2047 ? 0 : (i + 1) * 8), 0, 0, 0x20}});
        put_dir(image, 0, 33, root);
        put_dir(image, 0, 50, children);
        const auto result = Xiso::open(reader(image), image.size());
        CHECK(!result && result.error().contains("too many entries"));
    }

    namespace fs = std::filesystem;
    const auto top = (fs::temp_directory_path() / "qilin_input_cases").concat("-" + std::to_string(std::random_device{}()));
    fs::create_directories(top);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
    } cleanup{top};
    const auto write = [](const fs::path& path, const auto& data) {
        std::ofstream f(path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    };
    const auto file = top / "default.xbe";
    CHECK(!read_xbe_file(top));
    std::ofstream(file, std::ios::binary).close();
    CHECK(!read_xbe_file(file));
    fs::resize_file(file, kMaxExecutableBytes + 1);
    CHECK(!read_xbe_file(file));
    CHECK(!Xbe::load(utf8_path(file)));
    const auto oversized = identify(top);
    CHECK(oversized.code == 2 && oversized.message.contains("executable exceeds 64 MB"));
    const auto executable = make_xbe();
    write(file, executable);
    const auto loaded = read_xbe_file(file);
    CHECK(loaded && *loaded == executable);
    CHECK(Xbe::load(utf8_path(file)).has_value());

    const auto loaded_folder = load_game_executable(utf8_path(top));
    CHECK(loaded_folder && *loaded_folder == executable);
    CHECK(!is_disc_image(utf8_path(file)));
    CHECK(!find_extracted_xbe(file));
    const auto mixed_case = top / "mixed";
    fs::create_directory(mixed_case);
    write(mixed_case / "Default.XBE", executable);
    const auto named = load_game_executable(utf8_path(mixed_case / "default.xbe"));
    CHECK(named && *named == executable);
    CHECK(Xbe::load(utf8_path(mixed_case / "default.xbe")).has_value());
    if (!fs::exists(mixed_case / "default.xbe")) {
        fs::create_directory(mixed_case / "default.xbe");
        const auto selected = find_extracted_xbe(mixed_case);
        CHECK(selected && *selected == mixed_case / "Default.XBE");
        write(mixed_case / "DEFAULT.xbe", executable);
        const auto ambiguous = load_game_executable(utf8_path(mixed_case));
        CHECK(!ambiguous && ambiguous.error().contains("multiple files named default.xbe"));
        CHECK(identify(mixed_case).message.contains("multiple files named default.xbe"));
    }

    const auto media = top / "disc.bin";
    write(media, std::string("arbitrary content"));
    CHECK(!is_disc_image(utf8_path(media)));
    auto image = make_disc();
    write(media, image);
    CHECK(is_disc_image(utf8_path(media)));
    const auto invalid_image_path = Xiso::open(utf8_path(top));
    CHECK(!invalid_image_path && invalid_image_path.error().contains("not a readable regular file"));
    {
        const auto parsed = Xiso::open(utf8_path(media));
        CHECK(parsed.has_value());
        if (parsed) {
            const auto& files = parsed->files();
            CHECK(!files.empty());
            std::vector<std::pair<XisoFile, std::vector<uint8_t>>> expected;
            for (const auto& entry : files) {
                if (!entry.directory && entry.size) {
                    auto contents = disc->read(entry);
                    CHECK(contents.has_value());
                    if (contents) expected.emplace_back(entry, std::move(*contents));
                }
            }
            CHECK(expected.size() >= 2);
            if (expected.empty()) return;
            std::array<int, 8> successful{};
            std::vector<std::future<void>> reads;
            for (size_t i = 0; i < successful.size(); ++i) {
                reads.push_back(std::async(std::launch::async, [&, i, copy = *parsed] {
                    for (size_t attempt = 0; attempt < 500; ++attempt) {
                        const auto& [entry, contents] = expected[(attempt + i) % expected.size()];
                        const auto result = copy.read(entry);
                        if (!result || *result != contents) return;
                    }
                    successful[i] = 1;
                }));
            }
            for (auto& read : reads) read.get();
            CHECK(std::ranges::all_of(successful, [](int value) { return value == 1; }));
        }
    }

    put32(image, 33 * 2048 + 8, 0);
    write(media, image);
    const auto empty_exe = load_game_executable(utf8_path(media));
    CHECK(!empty_exe && empty_exe.error().contains("empty default.xbe"));

    image = make_disc();
    put32(image, 32 * 2048 + 20, 0xFFFFFFFF);
    write(media, image);
    CHECK(is_disc_image(utf8_path(media)));
    CHECK(!Xiso::open(utf8_path(media)));

    image = make_disc();
    put32(image, 33 * 2048 + 8, uint32_t(kMaxExecutableBytes + 1));
    const auto iso = top / "large.iso";
    write(iso, image);
    fs::resize_file(iso, 70u << 20);
    CHECK(!load_game_executable(utf8_path(iso)));
    CHECK(identify(iso, {}, true).code == 2);

    // Selecting an existing empty directory is a successful extraction.
    image = make_disc();
    put32(image, 33 * 2048 + 32 + 8, 0);
    const auto empty = Xiso::open(reader(image), image.size());
    CHECK(empty.has_value());
    if (empty) {
        const auto extracted = extract_xiso(*empty, iso, top / "out", "audio");
        CHECK(extracted && extracted->files == 0 && fs::is_directory(top / "out" / "audio"));
    }
    // Files needing more room than any drive has: refused before one is written.
    {
        auto big = make_disc();
        big.resize(85 * 2048);
        put32(big, 32 * 2048 + 24, 8 * 32);
        std::vector<std::pair<uint32_t, DiscEntry>> root, children;
        for (uint32_t i = 0; i < 8; ++i)
            root.push_back({i * 32, {"d" + std::to_string(i), 0, uint16_t(i == 7 ? 0 : (i + 1) * 8), 50, 2048 * 32, 0x10}});
        for (uint32_t i = 0; i < 2048; ++i)
            children.push_back({i * 32, {"f" + std::to_string(i), 0, uint16_t(i == 2047 ? 0 : (i + 1) * 8), 1, UINT32_MAX, 0x20}});
        put_dir(big, 0, 33, root);
        put_dir(big, 0, 50, children);
        const auto huge = Xiso::open(reader(big), uint64_t(8) << 30);
        CHECK(huge.has_value());
        if (huge) {
            const auto extracted = extract_xiso(*huge, iso, top / "huge", {});
            CHECK(!extracted && extracted.error().contains("not enough room"));
            CHECK(fs::is_empty(top / "huge"));
        }
    }
    // Stopped partway (here, a file that can't be read): no default.xbe, which
    // comes last, so what was written isn't taken for the disc. What an
    // earlier stopped extraction left goes; a fresh one (another is running) stays.
    {
        const auto full = make_disc();
        const auto torn = Xiso::open([&](uint64_t offset, std::span<uint8_t> out) {
            return offset != 36 * 2048 && reader(full)(offset, out);
        }, full.size());
        CHECK(torn.has_value());
        const fs::path stopped = top / "stopped";
        for (const char* left : {".qilin-extract-0", ".qilin-extract-1"}) {
            fs::create_directories(stopped / left);
            write(stopped / left / "payload", std::string("part"));
        }
        fs::last_write_time(stopped / ".qilin-extract-0" / "payload", fs::file_time_type::clock::now() - std::chrono::hours(3));
        if (torn) {
            const auto extracted = extract_xiso(*torn, iso, stopped, {});
            CHECK(!extracted && extracted.error().contains("default.xbe"));
            CHECK(fs::is_regular_file(stopped / "audio" / "Track01.wma") && fs::is_regular_file(stopped / "media.dat"));
            CHECK(!fs::exists(stopped / "default.xbe") && !fs::exists(stopped / ".qilin-extract-0"));
            CHECK(fs::exists(stopped / ".qilin-extract-1" / "payload"));
        }
    }
    // --only from the disc's root, as `qilin disc` lists it ("/audio/").
    {
        const auto full = make_disc();
        const auto whole = Xiso::open(reader(full), full.size());
        CHECK(whole.has_value());
        if (whole) {
            const auto slashed = extract_xiso(*whole, iso, top / "slashed", "/audio/");
            CHECK(slashed && slashed->files == 1 && fs::is_regular_file(top / "slashed" / "audio" / "Track01.wma"));
        }
    }
}
