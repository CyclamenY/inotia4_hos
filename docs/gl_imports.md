# `libgame.so` OpenGL ES 导入函数清单与转接策略

`libgame.so` 动态依赖 `libGLESv1_CM.so`（OpenGL ES 1.1 固定功能管线），共导入 **58 个 `gl*` 函数**。

> **概念速通（给 C++ 开发者）**：
> - **GLES 1.1（固定管线）**：游戏直接调用 `glPushMatrix` / `glTranslatex` / `glVertexPointer` / `glTexEnvx` 等状态函数，GPU 按固定规则画图；其中大量后缀为 `x` 的函数使用 **16.16 定点数**（`GLfixed = int32_t`，除以 `65536.0f` 即为 `float`）。
> - **GLES 2.0/3.0（可编程管线）**：HarmonyOS 提供 `libGLESv2.so` / `libGLESv3.so`，不再保留矩阵栈、`glVertexPointer`、`glTexEnv*`、`glAlphaFunc` 等固定管线函数，而是改由 C++ shim 维护一份 CPU 端状态机 + 矩阵栈，在真正 `glDrawArrays` / `glDrawElements` 时把状态传给通用 Vertex/Fragment Shader。

## 1. 分类统计

| 分类 | 数量 | 说明 |
| :--- | ---: | :--- |
| **直接透传 / 轻量状态同步**（`libGLESv2.so` 已有） | 26 | 可直接链接 `libGLESv2.so`；其中状态/绘制相关函数需在 shim 中同步状态并在绘制前绑定 shader |
| **GLES 1.1 专有，需在 C++ shim 中模拟**（`libGLESv2.so` 无） | 32 | 矩阵栈（8）、定点/变换（5）、顶点属性指针与客户端状态（6）、纹理环境与参数（4）、Alpha/光照/着色/查询等（9） |
| **合计** | **58** | — |

## 2. 已存在于 `libGLESv2.so` 的 26 个函数

| 函数 | Shim 策略 | 说明 |
| :--- | :--- | :--- |
| `glActiveTexture` | 状态同步 + 透传 | 记录当前纹理单元（通常 0 / 1） |
| `glBindTexture` | 状态同步 + 透传 | 记录当前绑定的纹理 ID（用于判断是否有有效纹理） |
| `glBlendFunc` | 透传 | 直接调用 GLES 2.0 |
| `glClear` | 透传 | 直接调用 GLES 2.0 |
| `glClearColor` | 透传 | 直接调用 GLES 2.0 |
| `glCompressedTexImage2D` | 透传 | 若遇到不支持的压缩格式需打日志确认 |
| `glCopyTexImage2D` | 透传 | 直接调用 GLES 2.0 |
| `glCopyTexSubImage2D` | 透传 | 直接调用 GLES 2.0 |
| `glDeleteTextures` | 透传 | 直接调用 GLES 2.0 |
| `glDepthMask` | 透传 | 直接调用 GLES 2.0 |
| `glDisable` | **拦截 + 透传** | 拦截 `GL_TEXTURE_2D`、`GL_ALPHA_TEST`、`GL_LIGHTING` 等固定管线枚举，不透传非法枚举到 GLES 2.0 |
| `glDrawArrays` | **拦截 + 提交 Shader** | 同步 MVP 矩阵、顶点属性、颜色/纹理/AlphaTest uniform 后调用真实 `glDrawArrays` |
| `glDrawElements` | **拦截 + 提交 Shader** | 同上，注意索引缓冲 / 客户端指针兼容 |
| `glEnable` | **拦截 + 透传** | 同 `glDisable` |
| `glFinish` | 透传 | 直接调用 GLES 2.0 |
| `glGenTextures` | 透传 | 直接调用 GLES 2.0 |
| `glGetError` | 透传 | 调试期可附带日志 |
| `glGetIntegerv` | **拦截 + 透传** | 对 `GL_MAX_TEXTURE_UNITS` 等旧枚举在 shim 返回合理值 |
| `glIsEnabled` | **拦截 + 透传** | 返回 shim 维护的固定管线开关状态 |
| `glScissor` | 透传 | 若外层做了等比缩放/黑边，需考虑坐标映射到实际视口 |
| `glStencilMask` | 透传 | 直接调用 GLES 2.0 |
| `glTexImage2D` | **拦截 + 透传** | 记录 level-0 纹理尺寸/`contentWidth`/`contentHeight`/格式并重置 `subImageUpdateCount`；对符合条件的静态 `GL_RGBA` + `GL_UNSIGNED_BYTE`（`<= 2048` 且非 `1×1`）整图上传执行一次性 CPU 透明边 RGB 外扩（不改 Alpha）；注意 `GL_ALPHA` / `GL_LUMINANCE_ALPHA` 等格式在 GLES 2.0 仍支持 |
| `glTexParameterf` | 透传 | 直接调用 GLES 2.0 |
| `glTexParameteri` | 透传 | 直接调用 GLES 2.0 |
| `glTexSubImage2D` | **拦截 + 状态同步 + 透传** | 首次 `(0,0)` 上传时记录有效 `contentWidth`/`contentHeight` 并对静态 `GL_RGBA` + `GL_UNSIGNED_BYTE`（非 `GL_ALPHA`、非动态更新、`<= 2048`）在临时缓冲执行一次性 2 圈透明边 RGB 外扩（不改 Alpha 与调用方源缓冲），递增 `subImageUpdateCount` 后调用 GLES 2.0/3.0 |
| `glViewport` | **拦截 + 透传** | 记录逻辑视口，配合 `XComponent` 横屏等比缩放与安全区偏移 |

## 3. 需由 GLES 1.1 → 2.0 Shim 实现的 32 个函数

### 3.1 矩阵栈与变换（12 个）

| 函数 | Shim 实现要点 |
| :--- | :--- |
| `glMatrixMode` | 切换当前矩阵栈（`GL_MODELVIEW` / `GL_PROJECTION` / `GL_TEXTURE`） |
| `glLoadIdentity` | 当前栈顶设为单位矩阵 `I` |
| `glLoadMatrixf` | 栈顶载入 4×4 `float` 列主序矩阵 |
| `glLoadMatrixx` | 16 个 `GLfixed` 转 `float` 后载入栈顶 |
| `glMultMatrixx` | `top = top * mat_x_to_f` |
| `glPushMatrix` | 压栈（建议栈深 ≥ 32，越界打日志防崩） |
| `glPopMatrix` | 弹栈 |
| `glOrthox` | 正交投影矩阵（`x` → `float`）右乘栈顶 |
| `glFrustumx` | 透视投影矩阵（`x` → `float`）右乘栈顶 |
| `glTranslatex` | 平移矩阵（`x` → `float`）右乘栈顶 |
| `glRotatex` | 绕轴 `(x,y,z)` 旋转 `angle` 度（`x` → `float`）右乘栈顶 |
| `glScalex` | 缩放矩阵（`x` → `float`）右乘栈顶 |

### 3.2 顶点数组与客户端状态（7 个）

| 函数 | Shim 实现要点 |
| :--- | :--- |
| `glEnableClientState` | 记录 `VERTEX_ARRAY` / `COLOR_ARRAY` / `TEXTURE_COORD_ARRAY` / `NORMAL_ARRAY` 开关 |
| `glDisableClientState` | 关闭对应数组开关 |
| `glClientActiveTexture` | 记录当前纹理坐标数组单元 |
| `glVertexPointer` | 保存 `(size, type, stride, pointer)`，支持 `GL_FIXED`（转换到临时 `float` 缓冲或 shader 乘 `1/65536`） |
| `glColorPointer` | 保存颜色数组指针（无数组时退回到常量 `current_color`） |
| `glTexCoordPointer` | 保存纹理坐标数组指针（按纹理单元分别记录） |
| `glNormalPointer` | 保存法线数组指针（2D 渲染大概率不实际启用，先存储状态） |

### 3.3 材质、纹理环境与颜色（7 个）

| 函数 | Shim 实现要点 |
| :--- | :--- |
| `glColor4x` | 更新全局常量颜色 `uCurrentColor`（16.16 定点转 `float`） |
| `glClearColorx` | 转 `float` 后调 `glClearColor` |
| `glTexEnvf` | 记录 `GL_TEXTURE_ENV_MODE`（重点：`GL_MODULATE` / `GL_REPLACE` / `GL_ADD` / `GL_DECAL`） |
| `glTexEnvx` | 转 `float`/枚举后同 `glTexEnvf` |
| `glTexEnvxv` | 支持 `GL_TEXTURE_ENV_COLOR` 等向量参数 |
| `glTexParameterx` | `param` 转 `GLint` 后调 `glTexParameteri` |
| `glAlphaFunc` | 记录 `alpha_func` 与 `alpha_ref`，在 Fragment Shader 中做 `discard`（例如 `GL_GREATER`） |

### 3.4 其他固定管线接口（6 个）

| 函数 | Shim 实现要点 |
| :--- | :--- |
| `glLineWidthx` | 转 `float` 后调 `glLineWidth` |
| `glPointSizex` | 记录点大小（若用到 `GL_POINTS` 则传给 Vertex Shader 的 `gl_PointSize`） |
| `glShadeModel` | 记录 `GL_FLAT` / `GL_SMOOTH`（MVP 阶段可默认 smooth，必要时再区分） |
| `glLightxv` | 记录光照参数 stub（2D 游戏通常仅初始化或空调用，运行时按实际路径确认） |
| `glGetFixedv` | 支持查询当前矩阵（`GL_MODELVIEW_MATRIX` 等）转定点数返回 |
| `glGetPointerv` | 返回 shim 保存的顶点/颜色/纹理/法线指针（注：`libGLESv3.so` 有同名 KHR 调试符号，**不要误链接**，务必由 shim 自己实现） |

## 4. 未见于字符串的扩展依赖

`libgame.so` 字符串表中未发现 `GL_OES_*` / `GL_EXT_*` / `GL_IMG_*` 扩展查询，说明渲染管线非常干净、标准。
