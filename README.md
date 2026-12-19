# Inotia 4（艾诺迪亚 4）HarmonyOS 移植工程

将原版《艾诺迪亚 4》（Inotia 4，v1.4.2，ARM64）移植到 HarmonyOS（目标设备 API 26，`compatibleSdkVersion` / `targetSdkVersion` = `6.0.0(20)`，ARM64）的非官方兼容性研究与移植工程。

技术路线为**原版 `libgame.so` + C++ 兼容桥**：

- **`loader/`**：自研最小化 AArch64 用户态 ELF64 加载器，直接从应用沙箱加载原版 Bionic ABI 的 `libgame.so`。
- **`bionic_compat/`**：面向 HarmonyOS musl 的 Bionic 外部符号与 ABI 适配层。
- **`gles_shim/`**：GLES 1.1 固定管线 → GLES 2.0/3.0 的轻量转接层。
- **`jni_bridge/`**：最小化 `JNIEnv` / `JavaVM` 伪装层与平台回调桥接（含 CJK 系统字体光栅化、`XmlStringStore` 文案解析、文本输入桥接、存档路径映射与离线 SDK bypass）。
- **`audio/`**：`stb_vorbis` + `OHAudio` 混音后端，支持 BGM 循环与音效播放。
- **单 HAP 自包含**：通过本地脚本将原版 `libgame.so`、`assets/`、`res/xml/` 暂存到 `app/entry/src/main/resources/rawfile/`（已加入 `.gitignore`），构建时打入 HAP（约 48–51 MB）；首次启动时异步释放到应用沙箱 `filesDir` 并写入清单完成标记，后续冷启动秒级跳过释放。

> **免责与合规声明**：
> - 本项目为非官方学习与兼容性技术研究项目，与 Com2uS 无任何关联；`Inotia 4` /《艾诺迪亚 4》等相关名称与商标均归原权利人所有。
> - 本仓库**不包含、不提供、也不分发**任何原版商业文件（`.xapk`、`.apk`、`.so`、`.dex`、`assets/`、`rawfile/`、解包产物）、签名私钥或构建产物。如需编译运行，请自行合法获取原版安装包。
> - 仓库中所有本机绝对路径均通过命令行参数或环境变量提供。

---

## 1. 工具与依赖版本

以下版本已在当前开发与真机验证环境中确认可用：

| 工具 / 组件 | 版本 | 说明 |
| :--- | :--- | :--- |
| **DevEco Studio** | `26.0.1.450`（build `261.23567.138.36.2601450`） | 含 ArkTS / Native / Toolchains |
| **OpenHarmony Native NDK** | `26.0.1.130`（`apiVersion 26`） | 含 `clang`、`llvm-readelf`、`llvm-nm`、`llvm-objdump`、`cmake`、`ninja` |
| **工程 SDK 目标** | `compatibleSdkVersion`: `6.0.0(20)` / `targetSdkVersion`: `6.0.0(20)` | 见 `app/build-profile.json5` |
| **hvigorw / hvigor** | `6.26.22` | `modelVersion`: `26.0.1` |
| **ohpm** | `26.0.1.220` | HarmonyOS 包管理工具 |
| **hdc** | `3.2.0f` | 设备部署、安装与 `hilog` 抓日志 |
| **Node.js** | `v24.14.1`（DevEco 内置）/ `v24.12.0`（系统） | 运行 `hvigorw` / `ohpm` |
| **Python** | `3.10.6` | `tools/` 全部脚本仅依赖标准库 |
| **CMake** | `3.27.0-rc4`（最低要求 `3.16`） | 宿主 C++ `gtest` 与 NDK 原生构建 |
| **Git** | `2.38.0.windows.1` | 版本管理 |
| **GoogleTest** | `v1.15.2` | 由 `app/tests/cpp/CMakeLists.txt` 通过 `FetchContent` 获取（或本地指定） |
| **@ohos/hypium** | `1.0.25` | ArkTS Local / Instrument 测试框架 |
| **@ohos/hamock** | `1.0.0` | ArkTS 测试 Mock 依赖 |
| **真机验证目标** | HarmonyOS `7.0.0.130`（API 26，`arm64-v8a`） | **加载原版 `libgame.so` 必须使用 ARM64 目标** |

> 提示：Windows 本机模拟器为 `x86_64`，仅适用于验证自研空壳 UI / 渲染桥；加载原版 ARM64 `libgame.so` 必须使用 ARM64 真机或云端 ARM64 设备。

---

## 2. 环境变量与参数配置

仓库追踪的文件中**不写死任何个人绝对路径**。请按本机实际安装位置设置以下环境变量（或通过对应 CLI 参数传入）：

| 环境变量 | 对应 CLI 参数 | 用途 | 优先级 / 说明 |
| :--- | :--- | :--- | :--- |
| `INOTIA4_XAPK` | `--xapk <path>` | 原版 `Inotia+4_1.4.2_APKPure.xapk` 文件路径 | `--xapk` > `INOTIA4_XAPK`；**未提供时脚本报错提示** |
| `DEVECO_STUDIO_HOME` | — | DevEco Studio 安装根目录 | 用于派生 `native/` 与 `toolchains/` 路径 |
| `DEVECO_SDK_HOME` | — | DevEco Studio SDK 目录（通常为 `<DevEco>/sdk`） | `hvigorw` 必需；也用于定位 NDK 和 `hdc` |
| `OHOS_NDK_HOME` | — | OpenHarmony Native NDK 目录 | 优先于 `DEVECO_SDK_HOME` / `OHOS_SDK_HOME` 定位 `llvm-*` |
| `OHOS_SDK_HOME` | — | 独立 OpenHarmony SDK 目录 | 备用定位 `native/` 与 `toolchains/` |
| `HDC_PATH` / `INOTIA4_HDC` | `--hdc <path>` | 显式指定 `hdc` 可执行文件路径 | `--hdc` > `HDC_PATH` > `INOTIA4_HDC` > `PATH` > SDK 环境变量 |
| `INOTIA4_GTEST_SOURCE_DIR` | `-DINOTIA4_GTEST_SOURCE_DIR=<dir>` | 离线本地 GoogleTest 源码目录（可选） | 未设置时 CMake 从 GitHub 下载 `v1.15.2` |
| `INOTIA4_LIBGAME_SO` | — | 可选：本地 `libgame.so` 路径 | 仅用于 `loader_test.cpp` 的可选真机二进制冒烟测试 |

### 示例：设置当前终端环境变量

**PowerShell：**

```powershell
$env:DEVECO_STUDIO_HOME = "<path-to-DevEcoStudio>"
$env:DEVECO_SDK_HOME    = "$env:DEVECO_STUDIO_HOME\sdk"
$env:INOTIA4_XAPK       = "<path-to-Inotia+4_1.4.2_APKPure.xapk>"
$env:Path               = "$env:DEVECO_STUDIO_HOME\tools\hvigor\bin;$env:DEVECO_STUDIO_HOME\tools\ohpm\bin;$env:DEVECO_SDK_HOME\default\openharmony\toolchains;$env:Path"
```

**Git Bash：**

```bash
export DEVECO_STUDIO_HOME="<path-to-DevEcoStudio>"
export DEVECO_SDK_HOME="${DEVECO_STUDIO_HOME}/sdk"
export INOTIA4_XAPK="<path-to-Inotia+4_1.4.2_APKPure.xapk>"
export PATH="${DEVECO_STUDIO_HOME}/tools/hvigor/bin:${DEVECO_STUDIO_HOME}/tools/ohpm/bin:${DEVECO_SDK_HOME}/default/openharmony/toolchains:${PATH}"
```

---

## 3. 原版安装包获取与放置说明

要完整编译出**单 HAP 自包含**安装包，需要自行从 APKPure 下载以下固定版本的原版 XAPK：

| 字段 | 值 |
| :--- | :--- |
| **文件名** | `Inotia+4_1.4.2_APKPure.xapk` |
| **包名** | `com.com2us.inotia4.normal.freefull.google.global.android.common` |
| **versionName** | `1.4.2` |
| **versionCode** | `142001` |
| **文件大小** | `59,042,169` bytes（约 56.3 MB） |
| **SHA-256** | `762BDA409674A28553B441DADC3C8C742E32DFF998D0157BF9C67B81E7E15DC7` |

**PowerShell 校验 SHA-256：**

```powershell
Get-FileHash "$env:INOTIA4_XAPK" -Algorithm SHA256
```

### 文件应该放在哪里？（重要）

**不要**把 `.xapk`、`.apk`、`.so`、`assets/` 或 `res/xml/` 直接放进任何被 Git 追踪的目录。推荐按以下流程与目录摆放（相关目录均已写入 `.gitignore`）：

```text
<任意仓库外目录> 或 .work/input/
└── Inotia+4_1.4.2_APKPure.xapk       # 1. 下载后放置在此，通过 INOTIA4_XAPK 或 --xapk 指定
          │
          ▼  python tools/analyze/unpack_xapk.py --clean
.work/unpacked/                       # 2. 自动解包输出（gitignored）
└── apks/
    ├── config.arm64_v8a/lib/arm64-v8a/libgame.so
    └── com.com2us.inotia4.normal.freefull.google.global.android.common/
        ├── assets/
        └── res/xml/
          │
          ▼  python tools/assets/stage_rawfile.py --clean
app/entry/src/main/resources/rawfile/ # 3. 单 HAP 暂存目录（gitignored）
├── libgame.so
├── assets/
├── res/xml/
└── inotia4_bundle_manifest.json      # 自动生成的清单与 SHA-256 指纹
```

> 说明：编译 `app/` 时，`hvigorw` 会自动把 `app/entry/src/main/resources/rawfile/` 中的全部内容打包进 HAP；应用首次启动时会在 `configureRuntime()` 之前异步将它们释放到沙箱 `filesDir`（`libgame.so`、`assets/`、`res/xml/`）并写入完成标记文件。若 `rawfile/` 中不存在清单文件（例如纯空壳构建或 CI 环境），应用会自动跳过释放并回退到直接从 `filesDir` 读取。

---

## 4. 完整编译、测试与安装流程

### 步骤 1：解包原版 XAPK

```bash
# 确保已设置 INOTIA4_XAPK，或显式传入 --xapk "<path>"
python tools/analyze/unpack_xapk.py --clean
```

（可选）如需重新生成二进制接口分析 JSON 报告到 `.work/reports/`：

```bash
python tools/analyze/analyze_elf.py
python tools/analyze/analyze_dex.py
python tools/analyze/analyze_assets.py
```

### 步骤 2：暂存文件到 `rawfile/`（单 HAP 自包含）

```bash
python tools/assets/stage_rawfile.py --clean
```

如需切回不含商业文件的纯空壳开发态，可随时清理：

```bash
python tools/assets/stage_rawfile.py --clean-only
```

### 步骤 3：（可选）运行单元测试

```bash
# 1. Python 工具链单元测试（标准库 unittest）
python -m unittest discover -s tools/tests -v

# 2. 宿主 C++ 核心逻辑单元测试（gtest，零 NDK 依赖）
cmake -S app/tests/cpp -B .work/cpp_tests_build
cmake --build .work/cpp_tests_build --config Release
ctest --test-dir .work/cpp_tests_build --output-on-failure

# 3. ArkTS Hypium Local Test（在 app/ 目录下执行）
cd app
hvigorw test --mode module -p module=entry@default -p product=default --no-daemon
cd ..
```

### 步骤 4：构建 HAP

仓库中的 `app/build-profile.json5` 默认保持 `"signingConfigs": []`（不包含个人签名证书与密码）：

- **一键构建（推荐，无需提前把 `hvigorw`/`ohpm` 加入 `PATH`）**：

  只要设置了 `DEVECO_STUDIO_HOME`（或 `DEVECO_SDK_HOME`），`tools/build/build_hap.py` 会自动探测 `ohpm` 与 `hvigorw` 并派生环境变量：

```bash
# 已有 rawfile/ 或仅构建空壳时
python tools/build/build_hap.py --mode release

# 从 XAPK 一条命令完成：校验解包 -> 暂存 rawfile -> ohpm install -> 构建 Release HAP
python tools/build/build_hap.py --xapk "<path-to-Inotia+4_1.4.2_APKPure.xapk>" --mode release
```

- **手动执行无签名离线构建**（验证编译链路，无需签名证书）：

```bash
cd app
ohpm install
# Debug 未签名包（保留左上角调试 HUD）
hvigorw assembleHap --mode module -p product=default -p buildMode=debug --no-daemon
# Release 未签名包（自动隐藏调试 HUD）
hvigorw assembleHap --mode module -p product=default -p buildMode=release --no-daemon
cd ..
```

产出：`app/entry/build/default/outputs/default/entry-default-unsigned.hap`（含 `rawfile/` 时 Release 约 43.8 MB）。

- **签名构建（真机安装必需）**：
  1. 用 DevEco Studio 打开 `app/` 目录。
  2. 连接真机后进入 **File → Project Structure → Signing Configs**，勾选 **Automatically generate signature**（本地签名信息不要提交到 Git）。
  3. 之后可在 DevEco Studio 直接 Run，或在命令行执行：

```bash
cd app
# Debug 包（保留左上角调试 HUD 按钮与状态面板）
hvigorw assembleHap --mode module -p product=default -p buildMode=debug --no-daemon
# Release 包（自动隐藏调试 HUD）
hvigorw assembleHap --mode module -p product=default -p buildMode=release --no-daemon
cd ..
```

产出：`app/entry/build/default/outputs/default/entry-default-signed.hap`（含 `rawfile/` 时 Debug 约 49.1 MB，Release 约 44.0 MB）。

### 步骤 5：安装与运行

**单 HAP 自包含模式（推荐）**：只需安装签名后的 HAP 即可直接启动，无需再推送任何资源文件：

```bash
python tools/deploy/deploy_app.py install -t <device_id>
python tools/deploy/deploy_app.py start -t <device_id> --stop-first
python tools/deploy/hilog.py -t <device_id> --auto-pid --follow
```

**开发期快速调试模式（可选）**：若未暂存 `rawfile/`（空壳 HAP），仍可用 `tools/deploy/` 将文件直接推送到应用调试沙箱 `filesDir`：

```bash
python tools/deploy/deploy_app.py run -t <device_id> --with-libgame --with-assets --with-xml --clear --tail 50
```

> 卸载旧包测试干净首启释放流程：`python tools/deploy/deploy_app.py uninstall -t <device_id>`（不要加 `-k`）。

---

## 5. 仓库目录结构与本地私有目录

```text
inotia4_hos/
├── AGENTS.md                 # AI 协作规范与仓库护栏
├── README.md                 # 本说明文档
├── app/                      # HarmonyOS Stage 模式 Native C++ 工程
│   ├── entry/src/main/cpp/   # NAPI 壳、EGL 渲染、兼容桥（loader/bionic_compat/gles_shim/jni_bridge/audio）
│   ├── entry/src/main/ets/   # ArkTS UI（XComponent）、启动异步释放与安全区/弹窗桥接
│   ├── entry/src/main/resources/rawfile/  # [gitignored] 本地暂存的原版文件与清单 JSON
│   ├── entry/src/test/       # ArkTS Hypium Local Test
│   ├── entry/src/ohosTest/   # ArkTS Hypium Instrument Test
│   └── tests/cpp/            # 宿主 C++ gtest 单测
├── docs/                     # 技术规范与接口清单（见 docs/README.md）
├── tools/                    # Python 工具集（见 tools/README.md）
│   ├── common/               # 路径与环境变量探测
│   ├── analyze/              # XAPK 解包与 ELF/DEX/资源分析
│   ├── assets/               # rawfile 暂存与清单生成
│   ├── build/                # HAP 构建封装（自动探测 ohpm / hvigorw）
│   ├── deploy/               # hdc 部署与 hilog 过滤
│   └── tests/                # Python unittest
├── .work/                    # [gitignored] 本地解包产物、分析报告、CMake 构建目录等
└── .agents/                  # [gitignored] 本机 MCP 插件配置与 AI 技能目录（不随仓库分发）
    ├── plugins/
    └── skills/
```

---

## 6. 推荐安装的 MCP 与 Skill（AI 辅助开发可选）

为保持仓库精简并避免再分发无明确许可证的第三方文件，`.agents/plugins/` 与 `.agents/skills/` 已从 Git 仓库移除（加入 `.gitignore`）。如果使用 AI 编程助手协作开发 HarmonyOS 工程，建议按需在本地安装以下 MCP 与 Skill：

### 推荐 MCP Server

| 名称 | 用途 | 来源 / 接入方式 |
| :--- | :--- | :--- |
| **`harmonyos_developer_knowledge`** | 实时检索 HarmonyOS 官方开发指南、API 参考与 FAQ（提供 `searchDocuments`、`getDocumentsById`） | 华为官方远程 MCP 服务：`https://connect-api.cloud.huawei.com/api/developerknowledge/mcp` |
| **`devecocli_mcp`** | 调用本地 DevEco 工具链进行 `.ets`/C++ 静态检查、符号跳转与引用查询 | npm 包 `@deveco/deveco-cli`（运行 `cli.js serve mcp`，需通过环境变量 `PROJECT_PATH` 指向本仓库 `app/`） |
| **`github`**（可选） | 在 AI 助手中查询/管理 GitHub Issues 与 PR | GitHub 官方远程 MCP：`https://api.githubcopilot.com/mcp/` |

### 推荐 HarmonyOS Skill

以下技能用于约束 ArkTS/ArkUI 语法、测试、调试与崩溃分析，建议从对应官方/社区源按需安装到 `.agents/skills/`：

| Skill 名称 | 用途 | 来源 / 作者（与许可信息） |
| :--- | :--- | :--- |
| `hmos-arkui-develop-skill` | 编写 `.ets` 前的 ArkTS/ArkUI 约束与 API 速查 | author: `fanglin`（`MIT`） |
| `hmos-arkui-knowledge-retriever` | ArkUI / NDK C-API 知识检索路由 | HarmonyOS / ArkUI 技能包（本地按需安装） |
| `hmos-arkui-ndk-ui-node-skill` | ArkTS 与 Native C-API UI 节点混合开发检查 | author: `ArkUI-SEG`（`MIT`） |
| `hmos-arkts-syntax-checker` | ArkTS 语法检查与自动构建辅助 | [open-deveco/deveco-toolbox](https://github.com/open-deveco/deveco-toolbox) |
| `hmos-arkts-napi-side-effect-fixer` | NAPI 模块加载期副作用扫描与修复 | HarmonyOS 技能包（`MIT`） |
| `deveco-studio-codelinter` | 调用 DevEco CodeLinter 静态代码检查 | `harmonyos-dev-skills`（`MIT`） |
| `deveco-studio-verify` | 基于 `hdc` 的多设备安装、UI 验证与日志收集 | `harmonyos-dev-skills`（`MIT`） |
| `hmos-local-test` | 执行 ArkTS Hypium Local Test | HarmonyOS 技能包（本地按需安装） |
| `hmos-instrument-test` | 执行 ArkTS/C++ Instrument Test | HarmonyOS 技能包（本地按需安装） |
| `hmos-multidevice-avoid-areas` | 安全区、挖孔与状态/导航栏避让适配 | HarmonyOS 技能包（本地按需安装） |
| `hmos-window-immersive` | 窗口沉浸式全屏与系统栏样式指引 | HarmonyOS 技能包（`MIT`） |
| `hmos-dfx-analyzer` | FaultLog 分诊与冷启动性能分析 | Huawei Reliability Technology Lab（`MIT`） |
| `hmos-cppcrash-analysis` | Native 层 CppCrash 崩溃日志分析 | Huawei Reliability Technology Lab |
| `hmos-jscrash-analysis` | ArkTS/JS 层 JSCrash 闪退日志分析 | Huawei Reliability Technology Lab |
| `hmos-appfreeze-analysis` | AppFreeze 卡死/ANR 日志根因分析 | Huawei Reliability Technology Lab |

> 提示：本地安装时，若 MCP 配置文件中包含本机 Python、`@deveco/deveco-cli` 或 `PROJECT_PATH` 绝对路径，请确保保持在 `.agents/plugins/` 下（已被 `.gitignore` 忽略），不要提交到 Git。

---

## 7. 常用文档索引

- [AGENTS.md](AGENTS.md) — 仓库约定、分支/提交规范与商业资源护栏
- [docs/README.md](docs/README.md) — 二进制拆解总览与接口规范文档索引
- [tools/README.md](tools/README.md) — Python 工具子包与命令行用法

---

## 8. 许可证

本项目自有代码与文档采用 [GNU General Public License v3.0 (GPL-3.0)](LICENSE) 协议开源。

- 第三方源码 `app/entry/src/main/cpp/third_party/stb_vorbis.c` 保持其原有 MIT / Public Domain 双许可。
- 本仓库不包含任何原版游戏二进制或资源文件；原版内容版权归原权利人所有。
