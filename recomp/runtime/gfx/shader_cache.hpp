#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace qilin::gfx {

// Local SPIR-V shared by the pipeline worker and the first live draw of a shader.
class ShaderCache {
public:
    struct Counts { size_t hits = 0, translations = 0; };

    void load(const std::filesystem::path& path);
    bool enabled() const { return !path_.empty(); }
    std::vector<uint32_t> find(std::string_view key);
    void remember(std::string key, const std::vector<uint32_t>& code);
    void save();
    Counts counts();

private:
    std::filesystem::path path_;
    std::mutex lock_;
    std::mutex save_lock_;  // saves cannot replace a newer snapshot with an older one
    std::map<std::string, std::vector<uint32_t>, std::less<>> modules_;
    size_t bytes_ = 0;
    bool dirty_ = false;
    uint64_t revision_ = 0;
    Counts counts_;
};

}  // namespace qilin::gfx
