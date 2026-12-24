// A game archive read back through the overlay the port serves over it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <istream>
#include <optional>
#include <streambuf>
#include <string>
#include <string_view>
#include <vector>

#include "cpk_patch.h"
#include "game_text.h"
#include "game_translation.h"

namespace osl_test {

using namespace osl;

// The bytes a reader of the archive gets through its overlay.
class OverlayBuf : public std::streambuf {
public:
    OverlayBuf(const std::filesystem::path& file, const ArchiveOverlay& overlay) : file_(file, std::ios::binary), overlay_(overlay) {}

    bool Read(uint64_t offset, size_t size, std::vector<uint8_t>& out) {
        out.assign(size, 0);
        file_.clear();
        file_.seekg(int64_t(offset));
        file_.read(reinterpret_cast<char*>(out.data()), std::streamsize(size));
        for (const auto& [at, bytes] : overlay_.patches) {
            const uint64_t lo = std::max(at, offset), hi = std::min(at + bytes->size(), offset + size);
            if (lo < hi) std::memcpy(out.data() + (lo - offset), bytes->data() + (lo - at), hi - lo);
        }
        return offset + size <= overlay_.length;
    }

protected:
    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode) override {
        pos_ = dir == std::ios_base::beg ? uint64_t(off) : dir == std::ios_base::cur ? pos_ + off : overlay_.length + off;
        setg(nullptr, nullptr, nullptr);
        return pos_type(off_type(pos_));
    }
    pos_type seekpos(pos_type p, std::ios_base::openmode m) override { return seekoff(off_type(p), std::ios_base::beg, m); }
    int_type underflow() override {
        if (pos_ >= overlay_.length) return traits_type::eof();
        const size_t n = size_t(std::min<uint64_t>(sizeof(chunk_), overlay_.length - pos_));
        std::vector<uint8_t> bytes;
        Read(pos_, n, bytes);
        std::memcpy(chunk_, bytes.data(), n);
        setg(chunk_, chunk_, chunk_ + n);
        pos_ += n;
        return traits_type::to_int_type(chunk_[0]);
    }

private:
    std::ifstream file_;
    const ArchiveOverlay& overlay_;
    uint64_t pos_ = 0;
    char chunk_[65536];
};

// A text container read back through the overlay, or nothing.
inline std::optional<TextContainer> ServedContainer(const std::filesystem::path& app0, const ServedArchive& served, std::string_view entry_path) {
    OverlayBuf buf(app0 / served.archive, served.overlay);
    std::istream in(&buf);
    CpkArchive archive;
    if (!archive.OpenStream(in)) return std::nullopt;
    const CpkEntry* entry = archive.Find(entry_path);
    if (!entry) return std::nullopt;
    std::vector<uint8_t> data;
    if (!buf.Read(entry->offset, entry->size, data)) return std::nullopt;
    if (entry->compressed()) data = CrilaylaDecompress(data);
    const std::optional<std::string> resource = TextResourceOf(entry_path);
    return resource ? ParseTextContainer(*resource, data) : std::nullopt;
}

} // namespace osl_test
