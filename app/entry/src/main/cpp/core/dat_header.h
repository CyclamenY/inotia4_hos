#ifndef INOTIA4_CORE_DAT_HEADER_H
#define INOTIA4_CORE_DAT_HEADER_H

#include <cstddef>
#include <cstdint>

namespace inotia4::core {

enum class DatKind {
    kInvalid,
    kUncompressed,
    kLzmaCompressed
};

struct DatHeaderInfo {
    DatKind kind = DatKind::kInvalid;
    uint32_t uncompressedSize = 0;
    uint32_t highSizeWord = 0;
    size_t payloadOffset = 0;
    uint8_t lzmaProps = 0;
    uint32_t dictSize = 0;
};

// Inspects the leading bytes of an Inotia 4 .dat asset (after stripping the ".jpg" suffix).
// Observed `.dat` container header layout:
//   - Compressed files (441/445): 01 00 + 5D 00 00 00 01 + uint32 uncompressed size + uint32 high word.
//   - Uncompressed files (4/445): raw payload without the 01 00 + LZMA header.
DatHeaderInfo ParseDatHeader(const uint8_t* data, size_t size);

} // namespace inotia4::core

#endif // INOTIA4_CORE_DAT_HEADER_H
