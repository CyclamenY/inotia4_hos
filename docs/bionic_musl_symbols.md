# Bionic → musl 外部符号与 ABI 适配清单

> **概念速通（给 C++ 开发者）**：
> - 原版 `libgame.so` 基于 **Android NDK（Bionic C 库）** 编译，而 HarmonyOS 6 使用 **musl C 库**。
> - 虽然两者都是 Linux AArch64 用户态，但存在两类差异：
>   1. **符号名缺失**：Bionic 独有的 fortify 检查函数、日志、属性查询、errno/stdio 符号在 musl 中不存在。
>   2. **ABI / 结构体差异（更隐蔽！）**：即使符号名相同（如 `stat`、`fopen`、`pthread_mutex_t`、`fcntl`），两边结构体布局或常量值可能不同，直接透传会导致内存踩踏或返回错误结果。

## 1. 动态依赖与总览

- **目标架构**：`ELF64` / `AArch64`（little-endian）
- **`DT_NEEDED`**：`libGLESv1_CM.so`、`libdl.so`、`liblog.so`、`libc.so`、`libm.so`（**无 `libHercules.so`、无 `libOpenSLES.so`、无 `libz.so`**）
- **导入符号总数**：**232**（`gl*` 58 个 + 非 GL 174 个）
- **重定位类型**：`R_AARCH64_JUMP_SLOT` (3415)、`R_AARCH64_GLOB_DAT` (1946)、`R_AARCH64_RELATIVE` (1301)、`R_AARCH64_ABS64` (877)

## 2. 非 GL 外部符号分类（174 个）

| 分类 | 数量 | 代表符号 |
| :--- | ---: | :--- |
| `string_ctype` | 31 | `memcpy`, `memmove`, `strcmp`, `strtol`, `wcslen`, `wcstod` 等 |
| `filesystem_io` | 29 | `open`, `read`, `write`, `stat`, `fstat`, `lstat`, `statfs`, `opendir`, `readdir`, `fopen`, `fread`, `fwrite` 等 |
| `pthread` | 27 | `pthread_create`, `pthread_mutex_*`, `pthread_cond_*`, `pthread_rwlock_*`, `pthread_key_*`, `pthread_once` |
| `bionic_abi` | 21 | `__errno`, `__sF`, `__system_property_get`, `__open_2`, `__register_atfork`, `__*_chk`, `__stack_chk_fail`, `android_set_abort_message` |
| `libc_core` | 17 | `abort`, `atoi`, `qsort`, `rand`, `setjmp`, `longjmp`, `snprintf`, `sscanf`, `syscall`, `kill` |
| `other` | 16 | `__strncpy_chk2`, `getauxval`, `getpagesize`, `sincos`, `stdin`, `popen`, `pclose`, `system`, `syslog`, `swprintf`, `vasprintf`, `wmemchr`, `wmemcmp` |
| `network` | 11 | `socket`, `connect`, `getaddrinfo`, `sendto`, `recvfrom`, `select`, `fcntl`, `getsockopt` 等 |
| `time` | 9 | `time`, `gettimeofday`, `clock_gettime`, `clock`, `gmtime`, `localtime`, `nanosleep`, `sleep`, `usleep` |
| `memory` | 7 | `malloc`, `calloc`, `realloc`, `free`, `mmap`, `munmap`, `posix_memalign` |
| `cpp_runtime` | 2 | `__cxa_atexit`, `__cxa_finalize` |
| `libm` | 2 | `pow`, `sin` |
| `android_log` | 1 | `__android_log_print` |
| `dlfcn` | 1 | `dl_iterate_phdr` |

## 3. HarmonyOS 6 API 20 NDK sysroot 中缺失的 10 个非 GL 符号

经 `llvm-readelf` 与 NDK `sysroot/usr/lib/aarch64-linux-ohos/`（`libc.so`、`libm.so`、`libdl.so`、`libpthread.so`、`libhilog_ndk.z.so` 等 9 个库）实测比对，缺失如下：

| 符号（含版本） | 类型 | 推荐适配实现 |
| :--- | :---: | :--- |
| `__android_log_print` | FUNC | 转发至 `OH_LOG_Print`（`libhilog_ndk.z.so`） |
| `__errno@LIBC` | FUNC | 返回 musl `__errno_location()` |
| `__sF@LIBC` | OBJECT | 提供兼容的 `[stdin, stdout, stderr]` 伪表；**需核查 `libgame.so` 访问 `__sF` 的偏移步长**（Bionic `FILE` 结构体大小 ≠ musl） |
| `__system_property_get@LIBC` | FUNC | 返回离线默认值（如 `ro.product.model`、`ro.build.version.sdk` 等） |
| `__register_atfork@LIBC` | FUNC | 转发至 `pthread_atfork` |
| `__open_2@LIBC` | FUNC | 转发至 `open(path, flags, 0)` |
| `__FD_SET_chk@LIBC` | FUNC | 边界检查后执行 `FD_SET` |
| `__FD_ISSET_chk@LIBC` | FUNC | 边界检查后执行 `FD_ISSET` |
| `__strncpy_chk2@LIBC` | FUNC | 转发至 `strncpy`（按 `dst_len` 截断检查） |
| `android_set_abort_message@LIBC` | FUNC | 记录日志后直接返回 |

> 其余 11 个 `bionic_abi` 中的 `__memcpy_chk` / `__memset_chk` / `__strlen_chk` / `__stack_chk_fail` 等在 HarmonyOS musl `libc.so` 中已有同名符号，但仍建议在加载器层面验证运行时语义。

## 4. 重点 ABI / 结构体差异风险点

| 风险类别 | 关键函数 | 风险说明 |
| :--- | :--- | :--- |
| **标准流 `FILE*`** | `__sF`, `stdin`, `fopen`/`fread`/`fwrite`/`fclose`/`fprintf` | Bionic `FILE` 与 musl `FILE` 布局不同；建议所有 `FILE*` 调用经适配层处理，或用统一 handle 包装表转发 |
| **目录/文件状态** | `stat`, `fstat`, `lstat`, `statfs`, `opendir`, `readdir` | Bionic `struct stat` / `struct dirent` 字段偏移与 musl 不同，**必须做结构体转换** |
| **线程同步对象** | `pthread_mutex_t`, `pthread_cond_t`, `pthread_rwlock_t` | 对象尺寸与内部字段布局可能不同，建议在兼容层用指针映射表将 Bionic handle 映射到真实 musl 对象 |
| **`setjmp`/`longjmp`** | `setjmp`, `longjmp` | AArch64 `jmp_buf` 尺寸基本一致，但仍需确认实际是否被安全/异常处理路径触发 |
| **errno / `open` / `fcntl` / `mmap` 常量** | `open`, `fcntl`, `mmap` | AArch64 Linux 下大部分一致，但仍应检查 `O_*` / `F_*` / `errno`（如 `EAGAIN`/`EBUSY`）是否一致 |
| **`stdin` 全局对象** | `stdin` | 同 `__sF`，不能直接把 musl 的 `FILE*` 暴露给按 Bionic 偏移读取的代码 |
| **危险/不可用调用** | `system`, `popen`, `pclose`, `syscall`, `kill` | 沙箱环境下应拦截并返回错误/空实现，防止异常崩溃 |

## 5. 关于 `libHercules.so`

`libHercules.so`（0.66 MB）依赖 `libOpenSLES.so` 与 `libz.so`，导出仅 `JNI_OnLoad`，属于 Com2uS 反作弊/保护模块。因 `libgame.so` 不依赖它，**移植阶段直接不加载 `libHercules.so`**，节省掉对 OpenSLES 及相关 Bionic 符号的适配工作。
