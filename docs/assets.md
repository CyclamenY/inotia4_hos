# 资源目录结构与格式说明

主包 `assets/` 下共有 **736 个文件**，总大小 **35.25 MB**：
- `assets/common/game_res/`：**734 个游戏资源文件**（35.25 MB）
- `assets/dexopt/`：`baseline.prof`、`baseline.profm`（ART 预编译文件，**移植时忽略**）

## 1. 核心发现：`.jpg` 后缀伪装规则

`assets/common/game_res/` 下的**全部 734 个文件都追加了 `.jpg` 后缀**（Android 早期常用的 AAPT 免压缩技巧），但**没有任何一个是真正的 JPEG**。剥离末尾 `.jpg` 后的真实分布如下：

| 真实类型 | 数量 | 总大小 | Magic Header | 说明 |
| :--- | ---: | ---: | :--- | :--- |
| `.png` | 105 | 17.38 MB | `89 50 4E 47 0D 0A 1A 0A` | 标准 PNG 图片 |
| 无后缀音频（`SOUND/`） | 183 | 13.59 MB | `4F 67 67 53`（`OggS`） | 标准 Ogg Vorbis 音频 |
| `.dat` | 445 | 4.27 MB | 441 个 `01 00 5D 00 00 00 01`，4 个未压缩 | 游戏数据、地图、图集、多语言文本 |
| `.fnt` | 1 | 3,960 B | `FF 07 F7 F7 ...` | 位图字体数据（`font.fnt`） |

## 2. 音频资源

| 目录 | 数量 | 总大小 | 命名示例 |
| :--- | ---: | ---: | :--- |
| `game_res/SOUND/BGM/` | 13 | 11.35 MB | `BGM01.jpg` ~ `BGM13.jpg`（实为 Ogg） |
| `game_res/SOUND/SE/` | 170 | 2.24 MB | 音效 Ogg 文件 |

`libgame.so` 内置了完整的音频管理器符号（`SOUNDSYSTEM_*`、`SOUNDSYSTEM_PlayBGM`、`SOUNDSYSTEM_Play`、`SOUNDSYSTEM_StopBGM` 等，共 56 个符号）。音频桥接层将 `SOUND/BGM/%s`、`SOUND/SE/%s` 映射到 HarmonyOS 音频能力（当前采用 `stb_vorbis` + `OHAudio` 软混音）。

## 3. `.dat` 文件格式（LZMA 压缩）

对 445 个 `.dat.jpg` 逐一检测的结果：

- **441 个带 `01 00` 前缀的压缩文件**：
  - 偏移 `0..1`：`01 00`（压缩标志位）
  - 偏移 `2..6`：`5D 00 00 00 01`（LZMA 属性字节 + 16 MB 字典大小）
  - 偏移 `7..10`：32 位小端解压后大小
  - 偏移 `11..14`：高 4 字节（在 `eventdata.dat` / `memorytext_*.dat` 等 23 个文件中为 `00 00 00 00`，可被 Python `lzma.FORMAT_ALONE` 直接解压；在 `m0.dat` 等 418 个地图文件中非零，疑似旧打包工具写入的 4 字节字段或未清零高 32 位，需按 32 位长度解压）
  - 实测验证：`eventdata.dat.jpg`（75,683 B → 285,986 B）、`memorytext_zhhans.dat.jpg`（177,172 B → 649,235 B）、`m0.dat.jpg`（1,686 B → 2,941 B）均可成功解出。
- **4 个未压缩 `.dat` 文件**：
  - `i_imgfont.dat`（2,035 B）
  - `i_portrait.dat`
  - `i_title.dat`（29,678 B）
  - `i_worldmap.dat`
- **关键结论**：`libgame.so` 自身已内置 `LZMA_Compression_Decode` / `LzmaDecode` 等 10 个 LZMA 解压符号，因此**部署到 HarmonyOS `rawfile` 时无需预解压 `.dat`**，只需保持路径与 `CResource` 读取行为一致即可。

## 4. 多语言资源（保留策略）

游戏中已内置多语言文本与部分按钮图集，无需剥离：

- 文本表：`memorytext.dat`、`memorytext_en.dat`、`memorytext_e.dat`、`memorytext_de.dat`、`memorytext_fr.dat`、`memorytext_jp.dat`、`memorytext_zhhans.dat`、`memorytext_zhhant.dat`
- 按钮/标题图集：包含 `UI_BUT_ENG_*.png` / `UI_BUT_KOR_*.png`、`UI_TITLEMAIN_BUT_ENG_001.png` / `UI_TITLEMAIN_BUT_KOR_001.png`
- 字体相关：`font.fnt`、`i_imgfont.dat`（同时注意 `CFont` / `CSOGL_grpDrawStringByUTF8` 需结合系统字体光栅化处理非 ASCII 字符）

## 5. 本地存档文件线索（`libgame.so` 字符串表）

- `appinfo.dat` — 应用信息与设置（音量/语言/自动存档/画质等）
- `envinfo.dat` — 环境配置
- `save%d.dat` — 角色存档槽位
- `thpcheckslot%d.dat`（`1..4`）— 槽位校验辅助文件

MVP 阶段直接将 `libgame.so` 请求的可写目录指向 HarmonyOS 应用沙箱 `filesDir`（`context.filesDir`），保持原版二进制存档格式不变即可实现新建/读写/重启读档。
