# 技术分析与接口规范总览

本文档汇总 Inotia 4 v1.4.2（`Inotia+4_1.4.2_APKPure.xapk`）的工具链核查与二进制拆解结论，供维护兼容桥与分析脚本时查阅。

> 注意：仓库中**不包含**任何原版 `.xapk` / `.apk` / `.so` / `assets/` 及解包产物；所有分析数据均通过 `tools/` 下的 Python 脚本在本地 `.work/`（已加入 `.gitignore`）重新生成。

## 1. 开发环境参考

| 项目 | 说明 |
| :--- | :--- |
| **DevEco Studio** | `26.0.1.450`（通过 `DEVECO_STUDIO_HOME` 配置） |
| **HarmonyOS SDK** | `26.0.1.130`（API 26，工程兼容目标 `6.0.0(20)`） |
| **Native NDK** | `apiVersion 26` / `26.0.1.130`（含 `clang`、`llvm-readelf`、`llvm-nm`、`llvm-objdump`、`cmake`、`ninja`） |
| **OpenHarmony SDK** | 通过 `DEVECO_SDK_HOME` / `OHOS_NDK_HOME` 配置，当前构建使用 DevEco 内置 SDK `26.0.1.130` |
| **命令行工具** | `hdc 3.2.0f`、`hvigorw 6.26.22`、`ohpm 26.0.1.220`、`node`、Git Bash / PowerShell |
| **真机环境** | HarmonyOS `7.0.0.130`，API `26`，`arm64-v8a`（如 Mate 80 Pro Max） |
| **Python** | `3.10.6`（分析脚本零第三方依赖，仅用标准库 + NDK LLVM 工具） |
| **XAPK 输入源** | `Inotia+4_1.4.2_APKPure.xapk`（59,042,169 B ≈ 56.3 MB，通过 `--xapk` 或 `INOTIA4_XAPK` 指定） |

## 2. XAPK 拆分包结构

| APK 文件 | 大小 | DEX | `.so` | `assets/` | 备注 |
| :--- | ---: | ---: | ---: | ---: | :--- |
| `com.com2us.inotia4.normal.freefull.google.global.android.common.apk` | 52.60 MB | 2 | 0 | 736 | 主包：代码 + 全部游戏资源 |
| `config.arm64_v8a.apk` | 3.51 MB | 0 | 2 | 0 | 含 `libgame.so`（2.81 MB）与 `libHercules.so`（0.66 MB） |
| `config.en.apk` | 0.05 MB | 0 | 0 | 0 | 英文字符串分包 |
| `config.xxhdpi.apk` | 0.14 MB | 0 | 0 | 0 | 图标/密度资源分包 |

## 3. 核心拆解结论

1. **`libgame.so` 未剥离符号表**：包含 **8,600 个导出符号**（含 `SOUNDSYSTEM_*`、`SAVE_*`、`APPINFO_*`、`LZMA_*`、`CSOGL_grp*` 等），模块边界清晰。
2. **无需加载 `libHercules.so`**：`libgame.so` 的 `DT_NEEDED` 不依赖 `libHercules.so`（Com2uS 反作弊/安全库）。移植时直接跳过加载并忽略 `nativeHerculesInit`。
3. **GLES 1.1 → 2.0/3.0 桥接面很小**：仅导入 **58 个 `gl*` 函数**，其中 **26 个**已直接存在于 HarmonyOS `libGLESv2.so`，真正需要模拟的固定管线接口仅 **32 个**。
4. **Bionic → musl 缺失符号极少**：在全部 174 个非 GL 外部导入符号中，仅 **10 个**在 HarmonyOS 6 API 20 NDK sysroot 中缺失（其余重点关注结构体/常量 ABI 差异）。
5. **JNI 接口高度收敛**：`libgame.so` 导出 **65 个** `JNI_OnLoad` / `Java_*` 符号，与 `classes.dex` 一一对应；剔除登录/内购/广告/推送 SDK 后，真正需要驱动的核心生命周期与事件回调仅约 20~25 个。
6. **资源结构统一**：734 个游戏资源全部位于 `assets/common/game_res/` 下并统一追加 `.jpg` 后缀（PNG 105 个、OGG 183 个、`.dat` 445 个、`.fnt` 1 个），且多语言文本已内嵌。

## 4. 详细文档索引

- [gl_imports.md](./gl_imports.md) — 58 个 `gl*` 导入函数分类与 GLES 1.1 → 2.0 shim 策略
- [jni_interfaces.md](./jni_interfaces.md) — 65 个 JNI 导出接口、Java 类引用清单与离线 bypass 划分
- [bionic_musl_symbols.md](./bionic_musl_symbols.md) — 174 个非 GL 外部符号分类、10 个 NDK 缺失符号与 ABI 适配重点
- [assets.md](./assets.md) — 资源目录结构、`.jpg` 后缀规则、`.dat` LZMA 格式、音频与存档说明
- [loader_and_abi.md](./loader_and_abi.md) — 自定义 ELF64 AArch64 加载器、Bionic→musl ABI 适配与核心主循环启动链

## 5. 工具脚本复现命令

```bash
# 需先设置环境变量 INOTIA4_XAPK，或追加 --xapk <path>
python tools/analyze/unpack_xapk.py --clean
python tools/analyze/analyze_elf.py
python tools/analyze/analyze_dex.py
python tools/analyze/analyze_assets.py
```

输出 JSON 位于 `.work/reports/`（`xapk_summary.json`、`elf_report.json`、`dex_report.json`、`assets_report.json`），均已被 `.gitignore` 忽略。
