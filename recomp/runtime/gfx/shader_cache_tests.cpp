#include "shader_cache.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
}
}

int main() {
    namespace fs = std::filesystem;
    using qilin::gfx::ShaderCache;
    const auto root = fs::temp_directory_path() /
        ("qilin-shader-cache-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    if (!fs::create_directory(root, ec)) return 1;
    const auto path = root / "cache.bin", blocked = root / "blocked";
    // Synthetic SPIR-V headers suffice to exercise the cache container.
    const std::vector<uint32_t> first{0x07230203, 0x00010000, 0, 1, 0};
    auto second = first;
    second[3] = 2;
    ShaderCache cache;
    cache.load(path);
    cache.remember("first", first);
    cache.save();
    ShaderCache loaded;
    loaded.load(path);
    check(loaded.find("first") == first, "saved modules reload intact");
    fs::last_write_time(path, fs::file_time_type::clock::now() - std::chrono::hours(1), ec);
    check(!ec, "set an identifiable saved timestamp");
    const auto saved = fs::last_write_time(path);
    cache.save();
    check(fs::last_write_time(path) == saved, "a clean cache is not rewritten");
    cache.remember("first", second);
    cache.save();
    check(fs::last_write_time(path) == saved, "duplicate keys do not dirty or replace modules");
    cache.remember("second", second);
    cache.save();
    loaded.load(path);
    check(loaded.find("first") == first && loaded.find("second") == second, "new modules remain saveable after a successful save");

    check(fs::create_directory(blocked), "create a blocked cache destination");
    cache.load(blocked);
    check(cache.find("first").empty(), "loading a new path drops the previous cache state");
    cache.remember("retry", first);
    cache.save();
    check(fs::is_directory(blocked), "a failed replacement preserves its destination");
    check(fs::remove(blocked), "remove the blocked destination");
    cache.save();
    loaded.load(blocked);
    check(loaded.find("retry") == first, "a failed save remains dirty for retry");
    fs::remove(blocked, ec);
    fs::remove(path, ec);
    fs::remove(root, ec);
    return failures ? 1 : 0;
}
