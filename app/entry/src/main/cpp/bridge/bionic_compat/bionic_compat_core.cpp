#include "bridge/bionic_compat/bionic_compat_core.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <utility>

namespace inotia4::bridge::bionic_compat {
namespace {

std::mutex g_pathTranslatorMutex;
PathTranslatorFn g_filePathTranslator;
PathTranslatorFn g_statfsPathTranslator;

} // namespace

FakeStdioSlot ClassifyFakeFile(const void* ptr, const void* fakeBase) {
    if (ptr == nullptr || fakeBase == nullptr) {
        return FakeStdioSlot::kNotFake;
    }
    const auto addr = reinterpret_cast<uintptr_t>(ptr);
    const auto base = reinterpret_cast<uintptr_t>(fakeBase);
    if (addr < base || addr >= base + kFakeStdioTableSize) {
        return FakeStdioSlot::kNotFake;
    }
    const uintptr_t delta = addr - base;
    if ((delta % kBionicFileSize) != 0) {
        return FakeStdioSlot::kNotFake;
    }
    return static_cast<FakeStdioSlot>(delta / kBionicFileSize);
}

bool CheckFdBounds(int fd, size_t setSize) {
    return fd >= 0 && fd < kBionicFdSetSize && setSize >= kBionicFdSetBytes;
}

int LookupSystemProperty(std::string_view name, char* outValue, size_t outCap) {
    if (outValue == nullptr || outCap == 0) {
        return 0;
    }
    std::string_view value;
    // libgame.so only queries "ro.arch" (compiler-rt LSE atomics check for "exynos9810").
    // Returning empty string selects the safe generic AArch64 path.
    if (name == "ro.arch") {
        value = "";
    } else if (name == "ro.product.model") {
        value = "HarmonyOS";
    } else if (name == "ro.build.version.sdk") {
        value = "23";
    } else {
        value = "";
    }
    const size_t maxCopy = std::min(value.size(), outCap - 1);
    if (maxCopy > 0) {
        std::memcpy(outValue, value.data(), maxCopy);
    }
    outValue[maxCopy] = '\0';
    return static_cast<int>(maxCopy);
}

StrncpyChkStatus CheckedStrncpy(
    char* dst,
    const char* src,
    size_t n,
    size_t dstLen,
    size_t srcLen) {
    if (n > dstLen) {
        return StrncpyChkStatus::kDstOverflow;
    }
    if (src != nullptr && srcLen != static_cast<size_t>(-1)) {
        // Bionic __strncpy_chk2 passes src_len as the source buffer capacity (including NUL).
        // Never scan past srcLen bytes.
        const size_t copyCheck = std::min(n, srcLen);
        const void* nul = std::memchr(src, '\0', copyCheck);
        if (nul == nullptr && n > srcLen) {
            return StrncpyChkStatus::kSrcOverflow;
        }
    }
    if (dst != nullptr && src != nullptr && n > 0) {
        size_t i = 0;
        for (; i < n && src[i] != '\0'; ++i) {
            dst[i] = src[i];
        }
        for (; i < n; ++i) {
            dst[i] = '\0';
        }
    }
    return StrncpyChkStatus::kOk;
}

int MapAndroidLogPriorityToHilogLevel(int androidPriority) {
    // Android: UNKNOWN=0, DEFAULT=1, VERBOSE=2, DEBUG=3, INFO=4, WARN=5, ERROR=6, FATAL=7, SILENT=8
    // HarmonyOS LogLevel: LOG_DEBUG=3, LOG_INFO=4, LOG_WARN=5, LOG_ERROR=6, LOG_FATAL=7
    switch (androidPriority) {
        case 2: // ANDROID_LOG_VERBOSE
        case 3: // ANDROID_LOG_DEBUG
            return 3; // LOG_DEBUG
        case 4: // ANDROID_LOG_INFO
            return 4; // LOG_INFO
        case 5: // ANDROID_LOG_WARN
            return 5; // LOG_WARN
        case 6: // ANDROID_LOG_ERROR
            return 6; // LOG_ERROR
        case 7: // ANDROID_LOG_FATAL
            return 7; // LOG_FATAL
        default:
            return 4; // LOG_INFO
    }
}

StatSummary ReadStatSummaryFromBytes(const uint8_t* rawStat, size_t bufLen) {
    StatSummary summary;
    if (rawStat == nullptr) {
        return summary;
    }
    if (bufLen >= kStatModeOffset + sizeof(uint32_t)) {
        std::memcpy(&summary.mode, rawStat + kStatModeOffset, sizeof(uint32_t));
    }
    if (bufLen >= kStatSizeOffset + sizeof(int64_t)) {
        std::memcpy(&summary.size, rawStat + kStatSizeOffset, sizeof(int64_t));
    }
    if (bufLen >= kStatCtimOffset + sizeof(int64_t)) {
        std::memcpy(&summary.ctimeSec, rawStat + kStatCtimOffset, sizeof(int64_t));
    }
    return summary;
}

void SetSandboxPathTranslators(
    PathTranslatorFn filePathTranslator,
    PathTranslatorFn statfsPathTranslator) {
    std::lock_guard<std::mutex> lock(g_pathTranslatorMutex);
    g_filePathTranslator = std::move(filePathTranslator);
    g_statfsPathTranslator = std::move(statfsPathTranslator);
}

void ClearSandboxPathTranslators() {
    std::lock_guard<std::mutex> lock(g_pathTranslatorMutex);
    g_filePathTranslator = nullptr;
    g_statfsPathTranslator = nullptr;
}

std::string TranslateWith(
    const PathTranslatorFn& activeTranslator,
    std::string_view path) {
    PathTranslatorFn fn;
    {
        std::lock_guard<std::mutex> lock(g_pathTranslatorMutex);
        fn = activeTranslator;
    }
    if (fn) {
        std::string mapped = fn(path);
        if (!mapped.empty()) {
            return mapped;
        }
    }
    return std::string(path);
}

std::string TranslateSandboxFilePath(std::string_view path) {
    return TranslateWith(g_filePathTranslator, path);
}

std::string TranslateSandboxStatfsPath(std::string_view path) {
    return TranslateWith(g_statfsPathTranslator, path);
}

} // namespace inotia4::bridge::bionic_compat
