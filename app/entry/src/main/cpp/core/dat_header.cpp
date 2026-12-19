#include "core/dat_header.h"

namespace inotia4::core {
namespace {

constexpr size_t kLzmaHeaderSize = 15; // 2 (flag) + 1 (props) + 4 (dict) + 4 (size) + 4 (high word)

uint32_t ReadLe32(const uint8_t* ptr) {
    return static_cast<uint32_t>(ptr[0]) |
           (static_cast<uint32_t>(ptr[1]) << 8) |
           (static_cast<uint32_t>(ptr[2]) << 16) |
           (static_cast<uint32_t>(ptr[3]) << 24);
}

} // namespace

DatHeaderInfo ParseDatHeader(const uint8_t* data, size_t size) {
    DatHeaderInfo info{};
    if (data == nullptr || size == 0) {
        return info;
    }

    const bool hasLzmaPrefix = size >= kLzmaHeaderSize &&
                               data[0] == 0x01 &&
                               data[1] == 0x00 &&
                               data[2] == 0x5D;
    if (hasLzmaPrefix) {
        info.kind = DatKind::kLzmaCompressed;
        info.lzmaProps = data[2];
        info.dictSize = ReadLe32(data + 3);
        info.uncompressedSize = ReadLe32(data + 7);
        info.highSizeWord = ReadLe32(data + 11);
        info.payloadOffset = kLzmaHeaderSize;
        return info;
    }

    info.kind = DatKind::kUncompressed;
    info.uncompressedSize = static_cast<uint32_t>(size);
    info.payloadOffset = 0;
    return info;
}

} // namespace inotia4::core
