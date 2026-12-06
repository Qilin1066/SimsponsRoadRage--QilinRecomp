#include "file_io.hpp"

#include <cstdio>
#include <limits>
#include <sstream>
#include <streambuf>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}
struct FlushFailure : std::stringbuf {
    int sync() override { return -1; }
};
struct CountingReads : std::stringbuf {
    using std::stringbuf::stringbuf;
    unsigned reads = 0;
    std::streamsize xsgetn(char* data, std::streamsize count) override {
        ++reads;
        return std::stringbuf::xsgetn(data, count);
    }
};
}  // namespace

int main() {
    namespace io = qilin::host::file_io;
    std::stringstream file("old", std::ios::in | std::ios::out | std::ios::binary);
    uint64_t offset = std::numeric_limits<uint64_t>::max();
    check(io::write(file, offset, "new", 3), "append succeeds");
    check(offset == 3 && file.str() == "oldnew", "append resolves the end of file");
    offset = 1;
    check(io::write(file, offset, "X", 1) && file.str() == "oXdnew", "explicit offset still works");
    offset = std::numeric_limits<uint64_t>::max() - 2;
    check(!io::write(file, offset, "bad", 3) && file.str() == "oXdnew", "invalid offset does not write");
    check(io::flush(file), "ordinary flush succeeds");
    file.seekg(0);
    char bytes[16]{};
    file.read(bytes, sizeof bytes);
    check(file.eof() && io::flush(file), "read EOF does not turn into a flush failure");
    FlushFailure buffer;
    std::iostream broken(&buffer);
    check(!io::flush(broken), "flush failure reaches the caller");
    broken.clear();
    offset = 0;
    check(!io::write(broken, offset, "save", 4), "write is unsuccessful if its flush fails");

    // A header for a second voice must not evict the first voice's payload.
    std::string archive(0x18000, '\0');
    for (size_t i = 0; i < archive.size(); ++i) archive[i] = char((i / 3 + i / 4096) & 0xFF);
    CountingReads disc(archive, std::ios::in | std::ios::binary);
    std::istream stream(&disc);
    constexpr uint64_t first = 0x100, second = 0x9000;
    io::ArchiveReadAhead read_ahead;
    uint64_t stream_position = 0;
    char header[4]{};
    check(read_ahead.read(stream, stream_position, first, archive.size(), header, sizeof header) == sizeof header &&
          std::memcmp(header, archive.data() + first, sizeof header) == 0, "prime the first archive window");
    check(read_ahead.read(stream, stream_position, second, archive.size(), header, sizeof header) == sizeof header &&
          std::memcmp(header, archive.data() + second, sizeof header) == 0, "prime the second archive window");
    std::vector<char> payload(20472);
    for (const uint64_t start : {first + 8, second + 8}) {
        check(read_ahead.read(stream, stream_position, start, archive.size(), payload.data(), uint32_t(payload.size())) == payload.size() &&
              std::memcmp(payload.data(), archive.data() + start, payload.size()) == 0, "read an interleaved payload from its window");
    }
    check(disc.reads == 2 && stream_position == second + 0x8000, "two header reads cover both payloads without moving the stream");
    return failures ? 1 : 0;
}
