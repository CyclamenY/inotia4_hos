#ifndef INOTIA4_BRIDGE_BIONIC_COMPAT_BIONIC_COMPAT_CORE_H_
#define INOTIA4_BRIDGE_BIONIC_COMPAT_BIONIC_COMPAT_CORE_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace inotia4::bridge::bionic_compat {

// Bionic AArch64 sizeof(FILE) == 152 (0x98). Verified in docs/loader_and_abi.md §3.1:
// all 59 GOT references to __sF add #304 (2 * 152) to reach stderr.
constexpr size_t kBionicFileSize = 152;
constexpr size_t kFakeStdioSlotCount = 3;
constexpr size_t kFakeStdioTableSize = kBionicFileSize * kFakeStdioSlotCount;

// AArch64 Linux / Bionic / musl fd_set limits.
constexpr int kBionicFdSetSize = 1024;
constexpr size_t kBionicFdSetBytes = 128;

// Android __system_property_get buffer capacity (PROP_VALUE_MAX).
constexpr size_t kPropValueMax = 92;

enum class FakeStdioSlot {
    kNotFake = -1,
    kStdin = 0,
    kStdout = 1,
    kStderr = 2,
};

// Returns which fake __sF slot `ptr` matches (exact slot start address).
FakeStdioSlot ClassifyFakeFile(const void* ptr, const void* fakeBase);

// Returns true if `fd` and `setSize` satisfy Bionic __FD_SET_chk / __FD_ISSET_chk bounds.
bool CheckFdBounds(int fd, size_t setSize);

// Writes a safe offline value for __system_property_get into `outValue`.
// Returns the length of the written string (excluding null terminator), matching Bionic contract.
int LookupSystemProperty(std::string_view name, char* outValue, size_t outCap);

enum class StrncpyChkStatus {
    kOk = 0,
    kDstOverflow,
    kSrcOverflow,
};

// Pure validation + copy logic for __strncpy_chk2(dst, src, n, dstLen, srcLen).
// When returning kOk, copies up to `n` bytes and zero-pads the remainder just like strncpy.
StrncpyChkStatus CheckedStrncpy(
    char* dst,
    const char* src,
    size_t n,
    size_t dstLen,
    size_t srcLen);

// Maps Android android_LogPriority (2=VERBOSE..7=FATAL) to HarmonyOS LogLevel
// values (3=DEBUG, 4=INFO, 5=WARN, 6=ERROR, 7=FATAL) without pulling NDK headers.
int MapAndroidLogPriorityToHilogLevel(int androidPriority);

// Bionic AArch64 struct field offsets verified against HarmonyOS musl AArch64.
// These constants let both host tests and NDK static_asserts share one source of truth.
constexpr size_t kStatModeOffset = 16;
constexpr size_t kStatSizeOffset = 48;
constexpr size_t kStatCtimOffset = 104;
constexpr size_t kStatfsBsizeOffset = 8;
constexpr size_t kStatfsBlocksOffset = 16;
constexpr size_t kStatfsBavailOffset = 32;
constexpr size_t kDirentNameOffset = 19;

constexpr size_t kPthreadMutexSize = 40;
constexpr size_t kPthreadCondSize = 48;
constexpr size_t kPthreadRwlockSize = 56;

// Minimal field views used when inspecting raw Bionic-compatible structs.
struct StatSummary {
    uint32_t mode = 0;
    int64_t size = 0;
    int64_t ctimeSec = 0;
};

StatSummary ReadStatSummaryFromBytes(const uint8_t* rawStat, size_t bufLen);

using PathTranslatorFn = std::function<std::string(std::string_view)>;

// Registers optional thread-safe path translators used by stat/lstat/open/statfs wrappers.
void SetSandboxPathTranslators(
    PathTranslatorFn filePathTranslator,
    PathTranslatorFn statfsPathTranslator);
void ClearSandboxPathTranslators();

// Applies registered translators; returns the original path if no redirect applies.
std::string TranslateSandboxFilePath(std::string_view path);
std::string TranslateSandboxStatfsPath(std::string_view path);

} // namespace inotia4::bridge::bionic_compat

#endif // INOTIA4_BRIDGE_BIONIC_COMPAT_BIONIC_COMPAT_CORE_H_
