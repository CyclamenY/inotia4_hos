#include "bridge/bionic_compat/bionic_compat.h"

#include "bridge/bionic_compat/bionic_compat_core.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <hilog/log.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>

// HarmonyOS HiLog NDK config: LOG_APP marks application logs, LOG_DOMAIN identifies
// the subsystem (0x0000 default), and `%{public}s` prevents HiLog privacy redaction.
#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x0000
#define LOG_TAG "Inotia4Bionic"

#if defined(__aarch64__)
// Lock verified AArch64 Bionic <-> HarmonyOS musl ABI assumptions at compile time.
// See docs/loader_and_abi.md §3 & §6.
namespace inotia4_abi_check {
using namespace inotia4::bridge::bionic_compat;

static_assert(offsetof(struct stat, st_mode) == kStatModeOffset, "stat.st_mode offset mismatch");
static_assert(offsetof(struct stat, st_size) == kStatSizeOffset, "stat.st_size offset mismatch");
static_assert(offsetof(struct stat, st_ctim) == kStatCtimOffset, "stat.st_ctim offset mismatch");

static_assert(offsetof(struct statfs, f_bsize) == kStatfsBsizeOffset, "statfs.f_bsize offset mismatch");
static_assert(offsetof(struct statfs, f_blocks) == kStatfsBlocksOffset, "statfs.f_blocks offset mismatch");
static_assert(offsetof(struct statfs, f_bavail) == kStatfsBavailOffset, "statfs.f_bavail offset mismatch");

static_assert(offsetof(struct dirent, d_name) == kDirentNameOffset, "dirent.d_name offset mismatch");

static_assert(sizeof(pthread_mutex_t) == kPthreadMutexSize, "pthread_mutex_t size mismatch");
static_assert(sizeof(pthread_cond_t) == kPthreadCondSize, "pthread_cond_t size mismatch");
static_assert(sizeof(pthread_rwlock_t) == kPthreadRwlockSize, "pthread_rwlock_t size mismatch");
static_assert(sizeof(fd_set) == kBionicFdSetBytes, "fd_set size mismatch");

static_assert(EBUSY == 16, "EBUSY mismatch");
static_assert(ETIMEDOUT == 110, "ETIMEDOUT mismatch");
static_assert(EFAULT == 14, "EFAULT mismatch");
static_assert(ENOENT == 2, "ENOENT mismatch");
static_assert(EBADF == 9, "EBADF mismatch");
static_assert(EACCES == 13, "EACCES mismatch");
static_assert(PTHREAD_MUTEX_RECURSIVE == 1, "PTHREAD_MUTEX_RECURSIVE mismatch");
static_assert(F_GETFL == 3, "F_GETFL mismatch");
static_assert(F_SETFL == 4, "F_SETFL mismatch");
static_assert(O_NONBLOCK == 0x800, "O_NONBLOCK mismatch");
static_assert(O_CREAT == 0100, "O_CREAT mismatch");
static_assert(O_TRUNC == 01000, "O_TRUNC mismatch");
static_assert(PROT_READ == 1, "PROT_READ mismatch");
static_assert(PROT_WRITE == 2, "PROT_WRITE mismatch");
static_assert(MAP_PRIVATE == 2, "MAP_PRIVATE mismatch");
static_assert(__NR_rt_sigprocmask == 135, "__NR_rt_sigprocmask mismatch");
} // namespace inotia4_abi_check
#endif

namespace inotia4::bridge::bionic_compat {
namespace {

// Opaque fake Bionic __sF array: [stdin, stdout, stderr], each 152 bytes.
// Never pass these addresses directly to musl stdio functions; always run TranslateFile().
alignas(16) uint8_t g_fake_sF[kFakeStdioTableSize] = {};
FILE* g_fake_stdin = reinterpret_cast<FILE*>(&g_fake_sF[0]);

FILE* TranslateFile(FILE* stream) {
    switch (ClassifyFakeFile(stream, g_fake_sF)) {
        case FakeStdioSlot::kStdin: return stdin;
        case FakeStdioSlot::kStdout: return stdout;
        case FakeStdioSlot::kStderr: return stderr;
        case FakeStdioSlot::kNotFake:
        default: return stream;
    }
}

// --- 10 missing Bionic NDK symbols ---

int BionicAndroidLogPrint(int prio, const char* tag, const char* fmt, ...) {
    char msg[1024]{};
    va_list args;
    va_start(args, fmt);
    const int written = std::vsnprintf(msg, sizeof(msg), fmt != nullptr ? fmt : "", args);
    va_end(args);
    const auto level = static_cast<LogLevel>(MapAndroidLogPriorityToHilogLevel(prio));
    OH_LOG_Print(LOG_APP, level, LOG_DOMAIN, tag != nullptr ? tag : "libgame", "%{public}s", msg);
    return written;
}

int* BionicErrno() {
    return &errno;
}

int BionicSystemPropertyGet(const char* name, char* value) {
    if (name == nullptr) {
        if (value != nullptr) {
            value[0] = '\0';
        }
        return 0;
    }
    return LookupSystemProperty(name, value, kPropValueMax);
}

int BionicRegisterAtfork(void (*prepare)(void), void (*parent)(void), void (*child)(void)) {
    return pthread_atfork(prepare, parent, child);
}

int BionicOpen2(const char* path, int flags) {
    if (path == nullptr) {
        errno = EINVAL;
        return -1;
    }
    const std::string resolved = TranslateSandboxFilePath(path);
    return open(resolved.c_str(), flags, 0);
}

int BionicOpen(const char* path, int flags, ...) {
    if (path == nullptr) {
        errno = EINVAL;
        return -1;
    }
    mode_t mode = 0;
    if ((flags & O_CREAT) != 0
#ifdef O_TMPFILE
        || (flags & O_TMPFILE) == O_TMPFILE
#endif
    ) {
        va_list args;
        va_start(args, flags);
        mode = static_cast<mode_t>(va_arg(args, int));
        va_end(args);
    }
    const std::string resolved = TranslateSandboxFilePath(path);
    return open(resolved.c_str(), flags, mode);
}

FILE* BionicFopen(const char* path, const char* mode) {
    if (path == nullptr || mode == nullptr) {
        errno = EINVAL;
        return nullptr;
    }
    const std::string resolved = TranslateSandboxFilePath(path);
    return std::fopen(resolved.c_str(), mode);
}

int BionicStat(const char* path, struct stat* buf) {
    if (path == nullptr) {
        errno = EINVAL;
        return -1;
    }
    const std::string resolved = TranslateSandboxFilePath(path);
    return stat(resolved.c_str(), buf);
}

int BionicLstat(const char* path, struct stat* buf) {
    if (path == nullptr) {
        errno = EINVAL;
        return -1;
    }
    const std::string resolved = TranslateSandboxFilePath(path);
    return lstat(resolved.c_str(), buf);
}

int BionicStatfs(const char* path, struct statfs* buf) {
    if (path == nullptr) {
        errno = EINVAL;
        return -1;
    }
    const std::string resolved = TranslateSandboxStatfsPath(path);
    return statfs(resolved.c_str(), buf);
}

DIR* BionicOpendir(const char* name) {
    if (name == nullptr) {
        errno = EINVAL;
        return nullptr;
    }
    const std::string resolved = TranslateSandboxFilePath(name);
    return opendir(resolved.c_str());
}

void BionicFdSetChk(int fd, void* set, size_t setSize) {
    if (!CheckFdBounds(fd, setSize) || set == nullptr) {
        OH_LOG_FATAL(LOG_APP, "__FD_SET_chk failed: fd=%{public}d setSize=%{public}zu", fd, setSize);
        std::abort();
    }
    FD_SET(fd, static_cast<fd_set*>(set));
}

int BionicFdIsSetChk(int fd, const void* set, size_t setSize) {
    if (!CheckFdBounds(fd, setSize) || set == nullptr) {
        OH_LOG_FATAL(LOG_APP, "__FD_ISSET_chk failed: fd=%{public}d setSize=%{public}zu", fd, setSize);
        std::abort();
    }
    return FD_ISSET(fd, static_cast<const fd_set*>(set));
}

char* BionicStrncpyChk2(char* dst, const char* src, size_t n, size_t dstLen, size_t srcLen) {
    const StrncpyChkStatus status = CheckedStrncpy(dst, src, n, dstLen, srcLen);
    if (status != StrncpyChkStatus::kOk) {
        OH_LOG_FATAL(LOG_APP,
                     "__strncpy_chk2 overflow: n=%{public}zu dstLen=%{public}zu srcLen=%{public}zu",
                     n, dstLen, srcLen);
        std::abort();
    }
    return dst;
}

void BionicSetAbortMessage(const char* msg) {
    OH_LOG_ERROR(LOG_APP, "abort message: %{public}s", msg != nullptr ? msg : "(null)");
}

// --- stdio wrappers translating fake Bionic FILE* slots to real musl FILE* ---

int BionicVfprintf(FILE* stream, const char* fmt, va_list ap) {
    if (stream == nullptr || fmt == nullptr) {
        return -1;
    }
    return std::vfprintf(TranslateFile(stream), fmt, ap);
}

int BionicFprintf(FILE* stream, const char* fmt, ...) {
    if (stream == nullptr || fmt == nullptr) {
        return -1;
    }
    va_list args;
    va_start(args, fmt);
    const int ret = std::vfprintf(TranslateFile(stream), fmt, args);
    va_end(args);
    return ret;
}

int BionicFflush(FILE* stream) {
    if (stream == nullptr) {
        return std::fflush(nullptr);
    }
    return std::fflush(TranslateFile(stream));
}

size_t BionicFwrite(const void* ptr, size_t size, size_t count, FILE* stream) {
    if (ptr == nullptr || stream == nullptr) {
        return 0;
    }
    return std::fwrite(ptr, size, count, TranslateFile(stream));
}

int BionicFputc(int ch, FILE* stream) {
    if (stream == nullptr) {
        return EOF;
    }
    return std::fputc(ch, TranslateFile(stream));
}

size_t BionicFread(void* ptr, size_t size, size_t count, FILE* stream) {
    if (ptr == nullptr || stream == nullptr) {
        return 0;
    }
    return std::fread(ptr, size, count, TranslateFile(stream));
}

char* BionicFgets(char* str, int num, FILE* stream) {
    if (str == nullptr || stream == nullptr || num <= 0) {
        return nullptr;
    }
    return std::fgets(str, num, TranslateFile(stream));
}

int BionicFeof(FILE* stream) {
    if (stream == nullptr) {
        return 1;
    }
    return std::feof(TranslateFile(stream));
}

int BionicFclose(FILE* stream) {
    if (stream == nullptr) {
        errno = EBADF;
        return EOF;
    }
    if (ClassifyFakeFile(stream, g_fake_sF) != FakeStdioSlot::kNotFake) {
        std::fflush(TranslateFile(stream));
        return 0;
    }
    return std::fclose(stream);
}

int BionicFgetc(FILE* stream) {
    if (stream == nullptr) {
        return EOF;
    }
    return std::fgetc(TranslateFile(stream));
}

// --- Anti-cheat / sandbox stubs (Protection::* in libgame.so) ---

int BionicSystemStub(const char* command) {
    OH_LOG_WARN(LOG_APP, "Blocked system(%{public}s)", command != nullptr ? command : "(null)");
    if (command != nullptr && std::strncmp(command, "ps > ", 5) == 0) {
        // Protection::isRunningMemoryHack() treats a missing redirect output file as
        // a memory-hack failure; create an empty file in-process instead of invoking a shell.
        const std::string resolved = TranslateSandboxFilePath(command + 5);
        const int fd = open(resolved.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd >= 0) {
            close(fd);
            return 0;
        }
    }
    return -1;
}

FILE* BionicPopenStub(const char* command, const char* mode) {
    OH_LOG_WARN(LOG_APP, "Blocked popen(%{public}s, %{public}s)",
                command != nullptr ? command : "(null)",
                mode != nullptr ? mode : "(null)");
    return nullptr;
}

int BionicPcloseStub(FILE* /*stream*/) {
    OH_LOG_WARN(LOG_APP, "Blocked pclose()");
    return -1;
}

int BionicKillStub(pid_t pid, int sig) {
    OH_LOG_WARN(LOG_APP, "Blocked kill(pid=%{public}d, sig=%{public}d)",
                static_cast<int>(pid), sig);
    return 0;
}

// --- 8-byte-aligned pthread_rwlock_t adapter (libunwind lock @ .bss 0x739394 is 4-byte aligned) ---

std::mutex g_rwlockMapMutex;
std::unordered_map<uintptr_t, std::unique_ptr<pthread_rwlock_t>> g_rwlockMap;

pthread_rwlock_t* GetAlignedRwlock(void* bionicLock) {
    if (bionicLock == nullptr) {
        return nullptr;
    }
    const auto key = reinterpret_cast<uintptr_t>(bionicLock);
    std::lock_guard<std::mutex> guard(g_rwlockMapMutex);
    auto it = g_rwlockMap.find(key);
    if (it != g_rwlockMap.end()) {
        return it->second.get();
    }
    auto realLock = std::make_unique<pthread_rwlock_t>();
    pthread_rwlock_init(realLock.get(), nullptr);
    pthread_rwlock_t* raw = realLock.get();
    g_rwlockMap.emplace(key, std::move(realLock));
    return raw;
}

int BionicRwlockRdlock(void* lock) {
    pthread_rwlock_t* realLock = GetAlignedRwlock(lock);
    return realLock != nullptr ? pthread_rwlock_rdlock(realLock) : EINVAL;
}

int BionicRwlockWrlock(void* lock) {
    pthread_rwlock_t* realLock = GetAlignedRwlock(lock);
    return realLock != nullptr ? pthread_rwlock_wrlock(realLock) : EINVAL;
}

int BionicRwlockUnlock(void* lock) {
    pthread_rwlock_t* realLock = GetAlignedRwlock(lock);
    return realLock != nullptr ? pthread_rwlock_unlock(realLock) : EINVAL;
}

template <typename T>
uintptr_t FnAddr(T fn) {
    return reinterpret_cast<uintptr_t>(fn);
}

} // namespace

void RegisterBionicCompatSymbols(loader::SymbolRouter& router) {
    // 10 symbols absent from HarmonyOS 6 API 20 NDK sysroot.
    router.RegisterBionicCompat("__android_log_print", FnAddr(&BionicAndroidLogPrint));
    router.RegisterBionicCompat("__errno", FnAddr(&BionicErrno));
    router.RegisterBionicCompat("__sF", reinterpret_cast<uintptr_t>(&g_fake_sF[0]));
    router.RegisterBionicCompat("__system_property_get", FnAddr(&BionicSystemPropertyGet));
    router.RegisterBionicCompat("__register_atfork", FnAddr(&BionicRegisterAtfork));
    router.RegisterBionicCompat("__open_2", FnAddr(&BionicOpen2));
    router.RegisterBionicCompat("open", FnAddr(&BionicOpen));
    router.RegisterBionicCompat("fopen", FnAddr(&BionicFopen));
    router.RegisterBionicCompat("stat", FnAddr(&BionicStat));
    router.RegisterBionicCompat("lstat", FnAddr(&BionicLstat));
    router.RegisterBionicCompat("statfs", FnAddr(&BionicStatfs));
    router.RegisterBionicCompat("opendir", FnAddr(&BionicOpendir));
    router.RegisterBionicCompat("__FD_SET_chk", FnAddr(&BionicFdSetChk));
    router.RegisterBionicCompat("__FD_ISSET_chk", FnAddr(&BionicFdIsSetChk));
    router.RegisterBionicCompat("__strncpy_chk2", FnAddr(&BionicStrncpyChk2));
    router.RegisterBionicCompat("android_set_abort_message", FnAddr(&BionicSetAbortMessage));

    // Standard stream pointer + wrappers translating fake Bionic FILE* slots.
    router.RegisterBionicCompat("stdin", reinterpret_cast<uintptr_t>(&g_fake_stdin));
    router.RegisterBionicCompat("fprintf", FnAddr(&BionicFprintf));
    router.RegisterBionicCompat("vfprintf", FnAddr(&BionicVfprintf));
    router.RegisterBionicCompat("fflush", FnAddr(&BionicFflush));
    router.RegisterBionicCompat("fwrite", FnAddr(&BionicFwrite));
    router.RegisterBionicCompat("fputc", FnAddr(&BionicFputc));
    router.RegisterBionicCompat("fread", FnAddr(&BionicFread));
    router.RegisterBionicCompat("fgets", FnAddr(&BionicFgets));
    router.RegisterBionicCompat("feof", FnAddr(&BionicFeof));
    router.RegisterBionicCompat("fclose", FnAddr(&BionicFclose));
    router.RegisterBionicCompat("fgetc", FnAddr(&BionicFgetc));

    // Anti-cheat / sandbox stubs.
    router.RegisterBionicCompat("system", FnAddr(&BionicSystemStub));
    router.RegisterBionicCompat("popen", FnAddr(&BionicPopenStub));
    router.RegisterBionicCompat("pclose", FnAddr(&BionicPcloseStub));
    router.RegisterBionicCompat("kill", FnAddr(&BionicKillStub));

    // 8-byte-aligned rwlock adapters for libunwind.
    router.RegisterBionicCompat("pthread_rwlock_rdlock", FnAddr(&BionicRwlockRdlock));
    router.RegisterBionicCompat("pthread_rwlock_wrlock", FnAddr(&BionicRwlockWrlock));
    router.RegisterBionicCompat("pthread_rwlock_unlock", FnAddr(&BionicRwlockUnlock));
}

} // namespace inotia4::bridge::bionic_compat
