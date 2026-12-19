# `libgame.so` 运行时 ABI 核查结论与装载方案定型

> 本文档基于本地解包的原版 `libgame.so`（ARM64, 2,950,872 B）与 `classes.dex`，使用 HarmonyOS 6 NDK 自带的 `llvm-readelf` / `llvm-objdump` 及自研 Python DEX 解析脚本完成实测核查。**本仓库不包含任何原版二进制或商业资源。**

> **概念速通（给 C++ 开发者）**：
> - **ELF 动态重定位**：Linux/Android 上 `.so` 是位置无关代码（PIC）。加载到随机基址 `base` 后，加载器必须按 `.rela.dyn` 和 `.rela.plt` 表把内部指针加上 `base`（`RELATIVE`），并把外部函数/全局变量地址填入 GOT 表（`JUMP_SLOT` / `GLOB_DAT` / `ABS64`）。
> - **`PT_GNU_RELRO`**：包含 GOT、`vtable`、`.init_array` 的段在重定位写完后由加载器通过 `mprotect(..., PROT_READ)` 设为只读，防篡改。
> - **`DT_INIT_ARRAY` / `DT_FINI_ARRAY`**：等同于 C++ 全局静态对象的构造函数 / 析构函数指针数组。

---

## 1. 基础构建信息与 ELF 布局

来自 `.note.android.ident`、`.comment` 与 `llvm-readelf -l -d -S`：

| 项目 | 实测结果 | 对装载器的意义 |
| :--- | :--- | :--- |
| **编译器 / 链接器** | Android NDK **r28** (`13004108`), `clang 19.0.0`, `LLD 19.0.0`（含少量 `clang 14.0.6` 静态库） | 现代 ELF 布局，使用 `DT_GNU_HASH`、`.relro_padding` |
| **目标 API** | Android **API 23** (`0x17`) | 标准 AArch64 LP64 ABI |
| **指令特性** | 静态 `compiler-rt` / `libunwind` 含 `paciasp` / `autiasp` / `bti c` | ARMv8.3+/ARMv9 原生支持，旧核视为 `NOP` |
| **`PT_TLS` 段** | **无（0 个）** | 无需实现 TLS 块分配、`TPIDR_EL0` 偏移管理或 `TLSDESC` |
| **`PT_LOAD` 段** | **3 个**，全部 **`0x4000`（16 KB）对齐**，总虚拟地址跨度 **`0x739bd0`（约 7.23 MB）** | 同时兼容 4 KB 与 16 KB 页大小内核 |
| **`DT_FLAGS` / `DT_FLAGS_1`** | **`BIND_NOW` / `NOW`** | 无需实现 PLT 延迟绑定，装载时一次性解析全部符号 |
| **`DT_NEEDED`** | `libGLESv1_CM.so`, `libdl.so`, `liblog.so`, `libc.so`, `libm.so` | 全部重定向到自研兼容层 + 系统库兜底 |
| **`DT_VERNEED`** | 仅 `LIBC` 版本标签（来自 `libdl.so`、`libc.so`、`libm.so`） | 自研加载器按裸符号名匹配即可 |

### 1.1 `PT_LOAD` 与特殊段

| 段 | VirtAddr | FileSiz | MemSiz | 初始权限 → 最终权限 | 内容 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `LOAD[0]` | `0x000000` | `0x2bd3d0` | `0x2bd3d0` | `RW` → **`R E`** | `.dynsym`, `.dynstr`, `.rela.*`, `.rodata`, `.eh_frame*`, `.text`, `__lcxx_override`, `.plt` |
| `LOAD[1]` (`GNU_RELRO`) | `0x2c13d0` | `0x00eff0` | `0x00fc30` | `RW` → **`R`** | `.data.rel.ro`, `.fini_array`, `.init_array`, `.dynamic`, `.got`, `.got.plt`, `.relro_padding` |
| `LOAD[2]` | `0x2d43c0` | `0x0038d0` | `0x465810` | `RW` → **`RW`** | `.data`（14.2 KB）+ `.bss`（4.4 MB，清零） |

---

## 2. 重定位分布与 `DT_INIT_ARRAY` / `DT_FINI_ARRAY`

### 2.1 重定位类型（仅 4 种，无 `IFUNC`、无 TLS 重定位）

| 所在节 | 类型 | 数量 | 计算公式（`B` = 加载基址，`S` = 符号地址，`A` = addend） |
| :--- | :--- | ---: | :--- |
| `.rela.dyn` | `R_AARCH64_RELATIVE` | 1,301 | `*(uint64_t*)(B + offset) = B + A` |
| `.rela.dyn` | `R_AARCH64_GLOB_DAT` | 1,946 | `*(uint64_t*)(B + offset) = S + A` |
| `.rela.dyn` | `R_AARCH64_ABS64` | 877 | `*(uint64_t*)(B + offset) = S + A` |
| `.rela.plt` | `R_AARCH64_JUMP_SLOT` | 3,415 | `*(uint64_t*)(B + offset) = S + A` |

- **关键核查**：全部 `UND`（外部导入）符号中，**只有 5 个**出现在非 `JUMP_SLOT` 重定位里（其余 2,898 条 `GLOB_DAT` / `ABS64` 均指向 `libgame.so` 内部已定义符号）：
  1. `__sF@LIBC`（`GLOB_DAT` ×1）
  2. `stdin@LIBC`（`GLOB_DAT` ×1）
  3. `fgetc@LIBC`（`GLOB_DAT` ×1，在 `json_loadf` 中作为函数指针存入栈结构体）
  4. `malloc@LIBC`（`GLOB_DAT` ×1、`ABS64` ×2、`JUMP_SLOT` ×1）
  5. `free@LIBC`（`GLOB_DAT` ×1、`ABS64` ×2、`JUMP_SLOT` ×1）

### 2.2 构造函数（`.init_array`，7 项）与析构函数（`.fini_array`，2 项）

全部槽位在文件中为 `0`，由 `R_AARCH64_RELATIVE` 在装载期填入：

| 槽位 | 目标偏移 | 实测行为 | 关键依赖 |
| :--- | :--- | :--- | :--- |
| `init_array[0]` | `0x2ab91c` | `compiler-rt` CPU 特性探测（LSE atomics） | `getauxval(AT_HWCAP=16)`、`__system_property_get("ro.arch", buf)` 与 `"exynos9810"` 比较 |
| `init_array[1]` | `0x2abc60` | `compiler-rt` CPU 特性/FMV 初始化 | `__system_property_get("ro.arch", buf)`、`getauxval(16)`、`getauxval(26)` |
| `init_array[2]` | `0x13a094` | 全局 C++ 容器初始化并注册析构 | `__cxa_atexit` |
| `init_array[3]` | `0x26dc10` | `operator new(40)` 构造 3 个全局对象 | `_Znwm`（内部定义）、`malloc` |
| `init_array[4]` | `0x26f0b8` | 初始化全局 `Mutex` 并注册析构 | `Mutex::Mutex()` → `pthread_mutexattr_*` / `pthread_mutex_init`、`__cxa_atexit` |
| `init_array[5]` | `0x275f1c` | 初始化 2 个全局矩阵/浮点结构体并注册析构 | `__cxa_atexit` |
| `init_array[6]` | `0x279840` | 初始化全局 `std::string` | `strlen`、`operator new`、`memcpy` |
| `fini_array[0]` | `0x1298a8` | 跳转到 `0x2ab7a4` 清理 | - |
| `fini_array[1]` | `0x129890` | 调用 `__cxa_finalize(dso_handle)` | `__cxa_finalize` |

> **关键发现**：`__system_property_get` 全二进制仅在这 2 处被调用，且只查 `"ro.arch"`；在 `bionic_compat` 中返回 `0`（或 `"harmonyos"`）即可安全走通用路径。

---

## 3. Bionic → musl 关键 ABI 实测核查

> 所有 musl 侧布局均直接核对自本地 HarmonyOS NDK `sysroot/usr/include/aarch64-linux-ohos/` 头文件。

### 3.1 `__sF` 与 `stdin`（标准流 `FILE*`）

- **`__sF` 步长确认**：反汇编全部 **59 处** GOT 引用（分布于 `libpng` 的 `png_error`/`png_warning`/`png_handle_*` 与静态 `libunwind`/`compiler-rt`），**59/59 全部是 `add x0/x3, reg, #304`**（`304 = 2 × 152` = `stderr`），**没有任何代码直接解引用 `FILE` 内部字段**。
  - Bionic AArch64 `sizeof(FILE) == 152`（`0x98`）。
  - 全部调用均作为不透明指针传给 `fprintf` / `fflush`。
- **`stdin` 确认**：全二进制仅 `json_loadf`（`0x21d2c0`）读取 `stdin`（`FILE**`），仅用于与传入参数做指针相等比较（`cmp x8, x0`），用于选择错误标签 `"<stdin>"` vs `"<stream>"`。
- **致命陷阱与适配方案**：若直接把伪造的 `uint8_t fake_sF[3 * 152]` 地址传给 musl 的 `fprintf` / `fflush` / `fwrite` / `fputc` / `fgetc`，会**立即解引用崩溃**。必须在 `bionic_compat` 中提供：
  - 导出 `uint8_t g_fake_sF[3 * 152]`（`stdin = &g_fake_sF[0]`，`stdout = &g_fake_sF[152]`，`stderr = &g_fake_sF[304]`）。
  - 导出 `FILE* g_fake_stdin = reinterpret_cast<FILE*>(&g_fake_sF[0])` 作为 `stdin` 符号。
  - 实现 `translate_file(FILE* f)` 辅助函数（命中 `g_fake_sF` 槽位时返回真实 musl `stdin`/`stdout`/`stderr`，其余指针原样透传），**包装全部 `stdio` 函数**（`fprintf`, `vfprintf`, `fflush`, `fwrite`, `fputc`, `fread`, `fgets`, `feof`, `fclose`, `fgetc`）。

### 3.2 文件系统与目录结构体（`stat` / `fstat` / `lstat` / `statfs` / `opendir` / `readdir`）

逐个核对真实调用点与字段偏移：

| 结构体 / 函数 | 调用点数与所在函数 | `libgame.so` 实际读取的偏移 | HarmonyOS musl AArch64 偏移 | 结论 |
| :--- | :--- | :--- | :--- | :--- |
| **`stat` / `fstat` / `lstat`** | `stat`: 4（`CS_fsIsExist`, `File::GetFullPathName`）<br>`fstat`: 3（`File::GetSize`, `File::GetAttributes`, `MMappedFile::Open`）<br>`lstat`: 3（`CS_fsFileAttribute`, `File::IsExist`, `File::GetAttributes`） | `+16`（`uint32_t st_mode`，测 `S_IFDIR=0x4000` / `S_IRUSR=0x100`）<br>`+48`（`int64_t st_size`）<br>`+104`（`int64_t st_ctim.tv_sec`） | `st_mode` = **16**<br>`st_size` = **48**<br>`st_mtim` = **88**, `st_ctim` = **104** | **字段偏移一致**（但 `File::GetAttributes` 把 `struct stat*` 暴露给上层，仍建议在 T3 用 `static_assert` 断言或显式转换以防万一） |
| **`statfs`** | `statfs`: 6（`CS_fsTotalSpace{,2}`, `CS_fsAvailable{,2}`, `textureStore::textureStore`） | `+8`（`f_bsize`）<br>`+16`（`f_blocks`）<br>`+32`（`f_bavail`）<br>栈缓冲 160 B | `f_bsize` = **8**<br>`f_blocks` = **16**<br>`f_bavail` = **32**<br>结构体 120 B | **完全一致**；注意 `CS_fs*` 硬编码查询 `"/data/"`，`textureStore` 先查 `"/sdcard/"` 失败后回退 `jGetUserDir()`（T3 可重定向至沙箱目录） |
| **`opendir` / `readdir` / `closedir`** | 各 2 个函数（`CS_fsList`, `CS_fsGetCounts`） | 仅读 `dirent + 19`（`d_name`），跳过 `"lib"`、`"."`、`".."` | `d_ino`(0..7), `d_off`(8..15), `d_reclen`(16..17), `d_type`(18), **`d_name`(19)** | **完全一致**（无须字段重排） |

### 3.3 `pthread_*` 同步原语与对齐陷阱

| 对象 / 常量 | `libgame.so`（Bionic AArch64）实测 | HarmonyOS musl AArch64 实测 | 结论 / 风险点 |
| :--- | :--- | :--- | :--- |
| **`pthread_mutex_t`** | **40 B**（`Event+56`, `Mutex+8`）；静态实例在 `.bss`（全零 `{0}`） | `int __i[10]` = **40 B**，静态初始化器 `{0}` | 尺寸一致，内部布局不同。`Event::*`/`Mutex::*` 通过与 40 字节全零比较判断有效性；musl `PTHREAD_MUTEX_RECURSIVE` 初始化后非零，可安全工作 |
| **`pthread_mutexattr_t`** | 8 B（栈上 `[sp]`）；`settype(attr, 1)` | 4 B；`PTHREAD_MUTEX_RECURSIVE == 1` | 安全（4 ≤ 8），常量值一致 |
| **`pthread_cond_t`** | **48 B**（`Event+8`）；与 48 字节全零比较判有效性 | `int __i[12]` = **48 B** | **注意**：musl `pthread_cond_init(c, NULL)` 后可能保持全零，导致 `Event::Close()` 跳过 `pthread_cond_destroy`（无功能崩溃，但建议在 T3 用句柄映射表或关注释放） |
| **`pthread_rwlock_t`** | 全部 8 次调用均在静态 `libunwind` 内，锁对象在 `.bss` **`0x739394`**（全零，**4 字节对齐而非 8 字节！**） | `int __i[14]` = **56 B**，`void *__p[7]`（声明 8 字节对齐） | **T3 重点风险**：`0x739394` 不是 8 字节对齐，若直接透传给 musl 且 musl 执行 64 位原子访问可能触发对齐问题。T3 建议按指针地址映射到 8 字节对齐的真实 `pthread_rwlock_t`（静态表或 `mutex` 保护的 `unordered_map`） |
| **`pthread_once_t`** | 1 次调用（静态 `libunwind`），对象在 `.bss` `0x739348`（全零） | `typedef int pthread_once_t;`（全零初始化） | 一致 |
| **`pthread_t` / `pthread_key_t`** | 8 B / 4 B | 8 B / 4 B | 一致 |
| **`errno` 返回码** | `Mutex::Wait` 判 `EBUSY == 16`；`Event::Wait` 判 `ETIMEDOUT == 110`；`libunwind` 判 `EFAULT == 14`；`CS_fsIsExist` 判 `ENOENT==2, EBADF==9, EACCES==13, ENAMETOOLONG==36` | `EBUSY=16`, `ETIMEDOUT=110`, `EFAULT=14`, `ENOENT=2`, `EBADF=9`, `EACCES=13` | 一致 |

### 3.4 其他关键系统调用与风险函数

| 符号 | 调用位置（实测） | T3 处理策略 |
| :--- | :--- | :--- |
| **`syscall(135, -1, ptr, 0, 8)`** | 仅 1 处：静态 `libunwind` 用 `__NR_rt_sigprocmask (135)` 探测指令地址可读性（判 `errno == EFAULT(14)`） | 与 HarmonyOS `__NR_rt_sigprocmask == 135` 一致；可透传，或在发生异常时直接返回 `-1` + `EFAULT` |
| **`system` / `popen` / `pclose` / `kill`** | **全部位于 `Protection::*`**（`isRunningMemoryHack`, `isRooted`, `checkSpeedHack("date +%s")`, `threadExitApplication` 自杀 `kill(pid, 9)`） | **全部 stub 拦截**：`system -> -1`, `popen -> nullptr`, `pclose -> -1`, `kill -> 0`（仅打日志，防止反作弊杀进程） |
| **`__FD_SET_chk` / `__FD_ISSET_chk`** | 仅 `NM_Select`，传入 `buf_size = 128`（`FD_SETSIZE=1024`） | 边界检查（`0 <= fd < 1024` 且 `set_size >= 128`）后调用 `FD_SET` / `FD_ISSET` |
| **`__open_2`** | 3 处（`CS_fsOpen`, `File::Open`, `__Create_Directories`） | 转发至 `open(path, flags, 0)` |
| **`__register_atfork`** | 1 处（`.text+0x5c`） | 转发至 `pthread_atfork` |
| **`__strncpy_chk2`** | 10 处 | 校验后转发至 `strncpy` |
| **`android_set_abort_message`** | 1 处（C++ `abort` 路径） | 打 `hilog` 日志后返回 |
| **`fcntl` / `mmap` / `open` 常量** | `F_GETFL=3`, `F_SETFL=4`, `O_NONBLOCK=0x800`, `O_CREAT=0100`, `O_TRUNC=01000`, `PROT_READ=1`, `PROT_WRITE=2`, `MAP_PRIVATE=2` | **与 HarmonyOS musl 完全一致** |
| **`setjmp` / `longjmp`** | 仅 `libpng`（`png_create_read_struct_2` / `png_error`） | musl AArch64 `__jmp_buf` 为 `unsigned long[22]`（176 B），直接透传并实测 PNG 解码错误路径 |
| **`dl_iterate_phdr`** | 1 处（静态 `libunwind` 查栈帧） | 自研加载器路径下可透传（或补充返回 `libgame.so` 自身 `eh_frame` 信息，仅 C++ 异常展开时需要） |

---

## 4. `JNI_OnLoad` 与 `CWrapper*` 启动调用顺序与参数（对照 `classes.dex`）

结合 `classes.dex` 字节码与 `libgame.so` 反汇编确认的真实启动顺序：

1. **装载与 `JNI_OnLoad(JavaVM* vm, void* reserved)`**（`MainActivity.<clinit>` → `System.loadLibrary("game")`，**跳过 `libHercules.so`**）：
   - 将 `vm` 存入全局；调用 `vm->GetEnv(&env, JNI_VERSION_1_6 /* 0x10006 */)`（vtable 偏移 `+48`）；检查返回值 `0` 且 `env != nullptr`。
   - 调用 `user_JNI_OnLoad(vm, reserved)`（**实测为空函数，仅单条 `ret` 指令**）。
   - 返回 `JNI_VERSION_1_6`。
   - 注：`MainActivity.nativeUseFmod()` 实测恒返回 `0`，无需调用。
2. **`CWrapper.nativeSetClass()`**（`CWrapper.<clinit>`）：
   - 向内部哈希表注册 **12 个类名 → `j*Initialize` 回调**：
     - `com.com2us.wrapper.game.CGameManager`
     - `com.com2us.wrapper.media.CSoundManager`
     - `com.com2us.wrapper.ui.CTextInput`
     - `com.com2us.wrapper.ui.CUserInput`
     - `com.com2us.wrapper.font.CFont`
     - `com.com2us.wrapper.font.CSGLFont`
     - `com.com2us.wrapper.kernel.CEventHandler`
     - `com.com2us.wrapper.WrapperUserDefined`
     - `com.com2us.wrapper.utility.CUtility`
     - `com.com2us.wrapper.network.CHttpManager`
     - `com.com2us.wrapper.function.CFunctionTaskRunner`
     - `com.com2us.wrapper.sensor.CSensor`
3. **`CWrapper.nativeInitialize(String className)`**（各 Wrapper 子类 `<init>` → `CWrapper.onCreate`）：
   - 传入上述完整 Java 类名字符串，触发内部对应 `j*Initialize(env, thiz)`。
4. **`CWrapperData.nativeInitialize(int tzRawOffsetMs)`**（`CWrapperData.<init>`）：
   - 参数为 `TimeZone.getDefault().getRawOffset()`（如 UTC+8 为 `28800000`，UTC 为 `0`）。
5. **`CWrapperData.nativeSetScreenSize(int, int, int, int, int, int)`**：
   - 将 6 个参数按 `uint16_t`（`strh`）连续写入 `0x338000 + 3846` 起的 12 字节区域。
6. **`CCommonAPI.nativeInitialize()`**：
   - 内部调用 `FindClass` + `NewGlobalRef` 缓存全局类引用。
7. **`CFont.nativeFontInitialize(int[] buf, int w, int h, int flag)`**：
   - 调用 `NewGlobalRef(buf)` 与 `GetIntArrayElements(buf, nullptr)` 获取字体像素缓冲区指针。
8. **`CEventHandler.nativeEventHandlerInitialize(ByteBuffer metaBuf, ByteBuffer ringBuf, int count, int elemSize)`**：
   - `classes.dex` 实测固定参数：
     - `metaBuf = ByteBuffer.allocateDirect(16)`（前 16 字节元数据，`native` 启动时会打印其中两个 `uint64`）
     - `ringBuf = ByteBuffer.allocateDirect(2048)`（`256 × 8` 字节事件环形队列，native byte order）
     - `count = 256`, `elemSize = 8`
   - 内部调用 `GetDirectBufferAddress`（vtable 偏移 `+1840`）保存裸指针。
9. **`CSensor.nativeSensorInitialize(float[] values)`**：
   - 调用 `GetFloatArrayElements` 保存 3 轴数组指针（可传全零 `float[3]`）。
10. **EGL 线程驱动**：
    - `CWrapperKernel.nativeSetSafeInsets(l, t, r, b)` → `SGL_SetSafeInsets`
    - `CWrapperKernel.nativeReapplyScreenSize(w, h)` → `SGL_ReapplyScreenSize`
    - `CWrapperKernel.nativeStart()` → `jWD_GetRendererType()`、`TM_Initialize()`、`__android_init()`、`InitializeApp(...)`、`CS_grpBegin()`（当 `rendererType == 2`）
    - `CWrapperKernel.nativeStartClet()` → 构造 `Protection` 并检查 `isRunningMemoryHack()` / `jWD_GetIsTerminateIfCracked()` → `isRooted()`（**`jni_bridge` 对 `jWD_GetIsTerminateIfCracked` 返回 `false` + `bionic_compat` stub 掉 `popen`/`system`/`kill` 可彻底旁路**）
    - **每帧调用**：`CWrapperKernel.nativeProcess()` → `jProcessEvent()`、`TM_Run()`、`ThreadProc()`
    - Surface 重建：`CWrapperKernel.nativeSurfaceRecreated()` → `__android_rebindAll()` + `handleCletEvent`

### 4.1 关键 `JNIEnv` 虚表函数偏移（实测确认）

| 偏移 | 槽位索引 | JNI 函数 |
| ---: | ---: | :--- |
| `+48` | 6 | `JavaVM::GetEnv` / `JNIEnv::FindClass` |
| `+168` | 21 | `NewGlobalRef` |
| `+248` | 31 | `GetObjectClass` |
| `+1352` | 169 | `GetStringUTFChars` |
| `+1496` | 187 | `GetIntArrayElements` |
| `+1512` | 189 | `GetFloatArrayElements` |
| `+1840` | 230 | `GetDirectBufferAddress` |

---

## 5. 装载方案对比与定型

| 维度 | 方案 1：自研最小 AArch64 用户态 ELF 加载器（**选定**） | 方案 2：`dlopen` + 同名占位库 |
| :--- | :--- | :--- |
| **拦截 `libc.so` 符号** | **完美支持**。仅对 `libgame.so` 自己的 GOT/PLT 做符号解析，完全不污染宿主进程 | **不可行**。`musl` `libc.so` 已占全局命名空间，且 HarmonyOS 命名空间禁止任意替换系统 `libc.so` |
| **解决 10 个缺失符号 + `FILE*` 包装** | 查表精准重定向 `fprintf`/`__sF`/`stdin`/`fgetc`/`system`/`popen`/`kill` | 无法按模块区分 `fprintf` / `fopen` / `fgetc` 归属，极易与宿主冲突或无限递归 |
| **实现复杂度** | **极低（约 400–600 行 C++）**：无 TLS、仅 4 种重定位、仅 3 个 `PT_LOAD`、仅 7 个 init 函数 | 表面简单，实际无法通过 Bionic/musl 冲突 |
| **诊断能力** | 未解析符号立即精确打印符号名，可在执行任何 `.init_array` 前断言清零 | 报错信息模糊 |
| **HarmonyOS 安全策略风险** | **待真机实测**：若 `mmap(PROT_READ|PROT_EXEC)` 匿名映射被 HarmonyOS 6 SELinux `execmem` / 代码签名拒绝，需启用备选方案 | 从 HAP 已签名 `libs/arm64-v8a/` 加载天然合规 |

### 5.1 最终决策与备选预案

- **主方案（T3 采用）**：**自研最小 AArch64 用户态 ELF 加载器**（`app/entry/src/main/cpp/bridge/loader/`），装载步骤：
  1. `mmap` 保留 `0x740000` 字节连续地址空间（按 `0x4000` 对齐）。
  2. 拷贝 3 个 `PT_LOAD` 段并清零 `.bss`（`LOAD[2]` 的 `memsz - filesz` 部分）。
  3. 按表执行 `R_AARCH64_RELATIVE`、`R_AARCH64_GLOB_DAT`、`R_AARCH64_ABS64`、`R_AARCH64_JUMP_SLOT`；符号解析顺序：**`gles_shim` → `bionic_compat` → `libgame.so` 自身导出 → `dlsym(RTLD_DEFAULT, sym)` 兜底**；未命中立即报错并打印符号名。
  4. `mprotect` 将 `LOAD[0]` 设为 `PROT_READ | PROT_EXEC`，将 `LOAD[1]`（`GNU_RELRO`）设为 `PROT_READ`。
  5. 对 `LOAD[0]` 调用 `__builtin___clear_cache` 刷新指令缓存（ARM64 必做，否则 I-cache 与 D-cache 不一致）。
  6. 依次调用 `.init_array[0..6]`。
- **备选预案（仅当真机拒绝匿名 `PROT_EXEC` 时触发）**：保留全部 `bionic_compat` / `gles_shim` / `jni_bridge` 代码不变，仅增加一个本地（gitignored）Python ELF 补丁脚本，修改暂存副本 `libgame.so` 的 `DT_NEEDED` 与冲突符号名指向自研 `libinotia4_compat.so`，再放入 HAP 由系统 `dlopen` 装载。

---

## 6. 必须转换或映射的结构体 / 符号 / 常量清单

| 类别 | 项目 | 必须处理的方式 |
| :--- | :--- | :--- |
| **标准流** | `__sF`, `stdin`, `fprintf`, `vfprintf`, `fflush`, `fwrite`, `fputc`, `fread`, `fgets`, `feof`, `fclose`, `fgetc` | 提供 `g_fake_sF[3 * 152]`（步长 152）与 `g_fake_stdin = &g_fake_sF[0]`，并在全部 stdio 包装函数中把 fake 指针映射回真实 musl `stdin`/`stdout`/`stderr` |
| **缺失 Bionic 符号（10 个）** | `__android_log_print`, `__errno`, `__sF`, `__system_property_get`, `__register_atfork`, `__open_2`, `__FD_SET_chk`, `__FD_ISSET_chk`, `__strncpy_chk2`, `android_set_abort_message` | 全部在 `bionic_compat` 显式实现 |
| **反作弊/沙箱拦截** | `system`, `popen`, `pclose`, `kill` | 全部 stub（`-1` / `nullptr` / `-1` / `0`）并记录日志 |
| **线程同步对齐保护** | `pthread_rwlock_rdlock` / `wrlock` / `unlock` | 针对 `0x739394`（4 字节对齐）建立指针 → 8 字节对齐真实 `pthread_rwlock_t` 映射表 |
| **结构体断言/转换** | `struct stat`（`st_mode@16`, `st_size@48`, `st_ctim@104`）、`struct statfs`（`f_bsize@8`, `f_blocks@16`, `f_bavail@32`）、`struct dirent`（`d_name@19`）、`pthread_mutex_t`（40 B）、`pthread_cond_t`（48 B）、`fd_set`（128 B） | 写入 C++ `static_assert` 锁定 HarmonyOS musl 侧布局；`stat`/`statfs`/`dirent` 与 musl 偏移一致，关注 `Event::Close()` 因 musl `cond_init` 全零而跳过 destroy 的现象 |
| **常量断言** | `EBUSY=16`, `ETIMEDOUT=110`, `EFAULT=14`, `ENOENT=2`, `EBADF=9`, `EACCES=13`, `PTHREAD_MUTEX_RECURSIVE=1`, `F_GETFL=3`, `F_SETFL=4`, `O_NONBLOCK=0x800`, `O_CREAT=0100`, `O_TRUNC=01000`, `PROT_READ=1`, `PROT_WRITE=2`, `MAP_PRIVATE=2`, `__NR_rt_sigprocmask=135` | 写入 C++ `static_assert` 锁定 |
| **路径重定向** | `statfs("/data/")`、`textureStore` `"/sdcard/"` / `"/sdcard/Android/data/..."` | 视 T6 沙箱实测按需重定向到应用沙箱目录 |
| **CPU / TLS 探测** | `getauxval(16 / 26)`、`syscall(135, ...)`、`dl_iterate_phdr` | `getauxval` 透传；`syscall(135)` 透传（必要时返回 `-1` + `EFAULT`）；`dl_iterate_phdr` 透传并在必要时补充 `libgame.so` 段信息 |
