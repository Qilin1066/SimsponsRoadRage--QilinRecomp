#include "shader_cache.hpp"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <span>
#include <utility>

#include "file_store.hpp"

namespace qilin::gfx {
namespace {

constexpr std::string_view kHeader = "QILINSC1" QILIN_SHADER_TRANSLATOR_ID;
constexpr size_t kMaxFile = 8 * 1024 * 1024;
constexpr size_t kMaxKey = 8 * 1024;
constexpr size_t kMaxWords = 64 * 1024;
constexpr size_t kEntryHeader = 2 * sizeof(uint32_t);
constexpr size_t kMaxEntries = 8192;

uint64_t checksum(std::string_view bytes) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char byte : bytes) hash = (hash ^ byte) * 1099511628211ull;
    return hash;
}

template<class T>
T take(std::string_view& bytes) {
    T value;
    std::memcpy(&value, bytes.data(), sizeof value);
    bytes.remove_prefix(sizeof value);
    return value;
}

bool valid_spirv(std::span<const uint32_t> code) {
    if (code.size() < 5 || code[0] != 0x07230203) return false;
    code = code.subspan(5);
    while (!code.empty()) {
        const uint32_t count = code.front() >> 16;
        if (!count || count > code.size()) return false;
        code = code.subspan(count);
    }
    return true;
}

}  // namespace

void ShaderCache::load(const std::filesystem::path& path) {
    std::lock_guard saving(save_lock_);
    std::lock_guard lock(lock_);
    path_ = path;
    modules_.clear();
    bytes_ = 0;
    dirty_ = false;
    ++revision_;
    counts_ = {};
    std::ifstream file(path_, std::ios::binary | std::ios::ate);
    const auto length = file ? std::streamoff(file.tellg()) : 0;
    if (length < std::streamoff(kHeader.size() + sizeof(uint64_t)) || length > std::streamoff(kMaxFile)) return;
    std::string contents(size_t(length), '\0');
    if (!file.seekg(0) || !file.read(contents.data(), std::streamsize(contents.size()))) return;
    std::string_view bytes = contents;
    if (!bytes.starts_with(kHeader)) return;
    bytes.remove_prefix(kHeader.size());
    const uint64_t expected = take<uint64_t>(bytes);
    if (checksum(bytes) != expected) return;

    decltype(modules_) modules;
    const size_t stored_bytes = bytes.size();
    while (!bytes.empty()) {
        if (bytes.size() < kEntryHeader || modules.size() == kMaxEntries) return;
        const uint32_t key_size = take<uint32_t>(bytes), words = take<uint32_t>(bytes);
        if (!key_size || key_size > kMaxKey || !words || words > kMaxWords) return;
        const size_t code_size = size_t(words) * sizeof(uint32_t);
        if (bytes.size() < key_size + code_size) return;
        std::string key(bytes.substr(0, key_size));
        bytes.remove_prefix(key_size);
        std::vector<uint32_t> code(words);
        std::memcpy(code.data(), bytes.data(), code_size);
        bytes.remove_prefix(code_size);
        if (!valid_spirv(code) || !modules.try_emplace(std::move(key), std::move(code)).second) return;
    }
    modules_ = std::move(modules);
    bytes_ = stored_bytes;
}

std::vector<uint32_t> ShaderCache::find(std::string_view key) {
    std::lock_guard lock(lock_);
    auto found = modules_.find(key);
    if (found == modules_.end()) {
        ++counts_.translations;
        return {};
    }
    ++counts_.hits;
    return found->second;
}

void ShaderCache::remember(std::string key, const std::vector<uint32_t>& code) {
    if (key.empty() || key.size() > kMaxKey || code.empty() || code.size() > kMaxWords) return;
    const size_t addition = kEntryHeader + key.size() + code.size() * sizeof(uint32_t);
    std::lock_guard lock(lock_);
    if (bytes_ + addition + kHeader.size() + sizeof(uint64_t) > kMaxFile || modules_.size() == kMaxEntries) return;
    if (modules_.try_emplace(std::move(key), code).second) {
        bytes_ += addition;
        dirty_ = true;
        ++revision_;
    }
}

void ShaderCache::save() {
    std::lock_guard saving(save_lock_);
    std::string output;
    std::filesystem::path path;
    uint64_t revision;
    {
        std::lock_guard lock(lock_);
        if (!dirty_ || path_.empty()) return;
        path = path_;
        revision = revision_;
        output = kHeader;
        output.resize(output.size() + sizeof(uint64_t));
        const auto append = [&](auto value) {
            output.append(reinterpret_cast<const char*>(&value), sizeof value);
        };
        output.reserve(output.size() + bytes_);
        for (const auto& [key, code] : modules_) {
            append(uint32_t(key.size()));
            append(uint32_t(code.size()));
            output.append(key);
            output.append(reinterpret_cast<const char*>(code.data()), code.size() * sizeof(uint32_t));
        }
    }
    const uint64_t hash = checksum(std::string_view(output).substr(kHeader.size() + sizeof(uint64_t)));
    std::memcpy(output.data() + kHeader.size(), &hash, sizeof hash);
    if (platform::atomic_write(path, output)) {
        std::lock_guard lock(lock_);
        if (revision_ == revision) dirty_ = false;
    }
}

ShaderCache::Counts ShaderCache::counts() {
    std::lock_guard lock(lock_);
    return counts_;
}

}  // namespace qilin::gfx
