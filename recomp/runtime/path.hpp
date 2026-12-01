#pragma once
// UTF-8/native filesystem conversion, with no platform API headers.
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>

namespace qilin {
inline std::filesystem::path native_path(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}
inline std::string utf8_path(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}
// fopen of a path: on Windows by its UTF-16 name (_wfopen), so a folder
// outside the code page opens; elsewhere by the native name, as before.
inline std::FILE* open_file(const std::filesystem::path& path, const char* mode) {
#if defined(_WIN32)
    const std::wstring wide_mode(mode, mode + std::char_traits<char>::length(mode));
    return _wfopen(path.c_str(), wide_mode.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

} // namespace qilin
