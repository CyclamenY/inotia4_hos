# `tools/` 工具目录说明

按职责分子目录管理，避免脚本平铺在根目录：

- `common/` — 公共辅助模块（路径解析、环境变量、DevEco Studio / NDK LLVM / `hdc.exe` / HAP 工具探测）
- `analyze/` — XAPK 解包与二进制分析脚本（`unpack_xapk.py`、`analyze_elf.py`、`analyze_dex.py`、`analyze_assets.py`）
- `assets/` — 本地 `rawfile` 资源暂存与版本/指纹清单工具（`stage_rawfile.py`）
- `build/` — HAP 构建封装脚本（`build_hap.py`，自动探测 `ohpm` / `hvigorw` 并可选串联解包与 `rawfile` 暂存）
- `deploy/` — `hdc` 设备部署、沙箱推送与 `hilog` 过滤工具（`deploy_app.py`、`hilog.py`、`hdc.py`）
- `tests/` — Python 工具链单元测试（标准库 `unittest`）

## 环境变量

所有本机绝对路径通过命令行参数或环境变量提供（完整清单见根目录 [README.md](../README.md)）：

- `INOTIA4_XAPK`（或 `--xapk <path>`）：原版 XAPK 路径（未设置时 `unpack_xapk.py` 报错提示）
- `DEVECO_STUDIO_HOME` / `DEVECO_SDK_HOME` / `OHOS_NDK_HOME` / `OHOS_SDK_HOME`：定位 NDK LLVM 工具与 `hdc`
- `HDC_PATH` / `INOTIA4_HDC`（或 `--hdc <path>`）：显式指定 `hdc` 路径

## 调用方式

支持直接运行或模块方式运行（无需手动设置 `PYTHONPATH`）：

```bash
# 需先设置 INOTIA4_XAPK 或显式传 --xapk <path>
python tools/analyze/unpack_xapk.py --clean
python tools/analyze/analyze_elf.py
python tools/analyze/analyze_dex.py
python tools/analyze/analyze_assets.py

# 暂存原版 libgame.so / assets / res/xml 到 app/entry/src/main/resources/rawfile/（单 HAP 自包含）
python tools/assets/stage_rawfile.py --clean
python -m tools.assets.stage_rawfile --clean-only

# 一键构建 HAP（自动从 PATH / DEVECO_STUDIO_HOME / DEVECO_SDK_HOME 探测 ohpm 与 hvigorw）
python tools/build/build_hap.py --mode release
python -m tools.build --xapk "<path-to-xapk>" --mode release
python tools/build/build_hap.py --mode debug --dry-run

# 设备部署、沙箱推送与日志抓取
python tools/deploy/deploy_app.py info -t <device_id>
python tools/deploy/deploy_app.py install -t <device_id>
python tools/deploy/deploy_app.py push-xml -t <device_id>
python tools/deploy/deploy_app.py run -t <device_id> --with-libgame --clear
python tools/deploy/hilog.py -t <device_id> --auto-pid --tail 50

# 或使用 python -m
python -m tools.analyze.unpack_xapk --clean
python -m tools.deploy run -t <device_id> --with-libgame
python -m tools.deploy.hilog -t <device_id> --auto-pid --follow

# 运行 Python 工具单元测试
python -m unittest discover -s tools/tests -v
```
