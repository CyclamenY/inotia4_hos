# JNI 接口与 Wrapper 回调清单

`libgame.so` 共导出 **65 个 JNI 入口**（`JNI_OnLoad` + 64 个 `Java_*` 函数），均与 `classes.dex` 中的 `native` 方法声明一一对应。

> **概念速通（给 C++ 开发者）**：
> - **JNI（Java Native Interface）**：Android 上 Java/Kotlin 与 C++ 互通的 C 函数指针表（`JNIEnv*`）。**HarmonyOS 6 没有 JVM**，因此我们的兼容层要在 C++ 里伪造一个最小化的 `JavaVM` 和 `JNIEnv` 结构体（函数表），当 `libgame.so` 调用 `env->FindClass(...)`、`env->CallStaticIntMethod(...)` 时，实际跳进我们自己写的 C++ 回调函数里，再按需转发到 ArkTS / HarmonyOS NDK API。
> - **`Java_<包名>_<类名>_<方法名>`**：这是静态 JNI 符号命名规则，由宿主主动调用 `libgame.so` 来驱动游戏初始化、每帧渲染、触控、暂停/恢复等。

## 1. 核心引擎与宿主驱动接口（必须实现，31 个）

### 1.1 引擎初始化与生命周期

| Java 类.方法 | DEX 签名 | 静态 | 移植处理 |
| :--- | :--- | :---: | :--- |
| `JNI_OnLoad` | `(JavaVM*, void*) -> jint` | - | 传入伪造 `JavaVM*`，接收并返回 `JNI_VERSION_1_6` |
| `MainActivity.nativeUseFmod` | （无 DEX 对应，导出备用） | - | 启动时核查是否需要调用 |
| `CWrapper.nativeSetClass` | `()V` | ✓ | 初始化阶段调用，缓存 Java 类引用 |
| `CWrapper.nativeInitialize` | `(Ljava/lang/String;)V` | ✗ | 核心初始化（传入包名或资源/配置字符串） |
| `CWrapper.nativeFinalize` | `(Ljava/lang/String;)V` | ✗ | 退出清理 |
| `CWrapperData.nativeInitialize` | `(I)V` | ✗ | 初始化 Wrapper 数据对象 |
| `CWrapperData.nativeSetScreenSize` | `(IIIIII)V` | ✗ | 传入渲染宽高、安全区/逻辑尺寸 |
| `CWrapperData.nativeFinalize` | `()V` | ✗ | 清理 Wrapper 数据 |
| `CCommonAPI.nativeInitialize` | `()V` | ✓ | 通用 API 层初始化 |
| `CCommonAPI.nativeUninitialize` | `()V` | ✓ | 通用 API 层释放 |
| `CFont.nativeFontInitialize` | `([IIII)V` | ✗ | 字体渲染缓冲区初始化（重要：影响文字显示） |
| `CEventHandler.nativeEventHandlerInitialize` | `(Ljava/nio/ByteBuffer;Ljava/nio/ByteBuffer;II)V` | ✗ | **触控/按键事件共享环形缓冲区**（传入伪造 DirectByteBuffer！） |
| `CEventHandler.nativeRemoveAll` | `()V` | ✗ | 清空事件队列 |
| `CSensor.nativeSensorInitialize` | `([F)V` | ✗ | 传空数组或 3 轴零值 |

### 1.2 主循环与窗口事件（`CWrapperKernel`）

| 方法 | DEX 签名 | 静态 | 作用 |
| :--- | :--- | :---: | :--- |
| `nativeStart` | `()V` | ✓ | 启动内核 |
| `nativeStartClet` | `()V` | ✓ | 启动游戏 Clet 主体 |
| `nativeProcess` | `()V` | ✓ | **每帧驱动入口**（在 EGL 线程按 vsync/timer 调用） |
| `nativeCheckQueueEvent` | `()V` | ✓ | 检查事件队列 |
| `nativeOnScreenSizeChanged` | `()V` | ✓ | 屏幕尺寸变化通知 |
| `nativeReapplyScreenSize` | `(II)V` | ✓ | 重新应用屏幕尺寸 |
| `nativeSetSafeInsets` | `(IIII)V` | ✓ | **直板挖孔/安全区避让参数** |
| `nativeSurfaceRecreated` | `()V` | ✓ | EGL Surface 重建回调（前后台切换） |
| `nativePause` / `nativePauseClet` | `()V` | ✓ | 切后台暂停 |
| `nativeResume` / `nativeResumeClet` | `()V` | ✓ | 切前台恢复 |
| `nativeDestroy` / `nativeDestroyClet` | `()V` | ✓ | 退出销毁 |

### 1.3 输入与系统回调

| Java 类.方法 | DEX 签名 | 静态 | 作用 |
| :--- | :--- | :---: | :--- |
| `WrapperUserDefined.nativeExitCB` | `()V` | ✓ | 退出回调 |
| `CTextInput.nativeCallback` | `(II)V` | ✗ | 文本输入弹窗回调（如角色起名） |
| `CUserInput.nativeCallback` | `([B)V` | ✗ | 用户输入回调 |

## 2. 联网 / 登录 / 内购 / 广告 / 安全 SDK（离线 Bypass，34 个）

按项目边界，以下导出函数无需在宿主中接真实 SDK，必要时仅在初始化阶段给空/离线返回值或直接忽略：

| 模块 | 导出数量 | 包含入口 |
| :--- | ---: | :--- |
| `ActiveUser`（登录/隐私/公告/年龄） | 12 | `jniInitialize`, `jniUninitialize`, `jniActiveUserNotifier`, `jniUserAgreeNotifier`, `jniNoticePopupNotifier`, `jniNoticeShowPopupNotifier`, `jniGetAgeRange*`, `jniShowAgeRangeUpdatePermission*`, `jniPermissionViewDataNotifier`, `jniRequestUserPermissionsNotifier` |
| `InAppV4`（内购） | 10 | `jniInAppV4Initialize`, `csPurchaseCB`, `csRestoreCB`, `csGetProductInfoCB`, `csGetBalanceInfoCB`, `csMarketListCB`, `csCheckPromotePurchaseCB`, `csIapV4LifecycleCB`, `csIapV4ShowInAppMessagesCB`, `csTransactionFinishCB` |
| `Mercury`（广告/交叉推广） | 5 | `nativeMercuryInitialize`, `nativeMercuryCallBack`, `nativeMercuryCallBackWithData`, `jniRequestGetBannerInfoNotifier`, `jniRequestUAInfoNotifier` |
| `HubBridge`（Com2uS Hive/Hub） | 2 | `callCSHubInitialize`, `hubCallbackWithJSON` |
| `CWrapperHttp`（HTTP 回调） | 3 | `nativeConnectCB`, `nativeConnectingCB`, `nativeIsExistConnectingCB` |
| `CUtility`（WebView 回调） | 1 | `nativeWebviewCB` |
| `MainActivity.nativeHerculesInit`（反作弊） | 1 | 跳过调用（且不加载 `libHercules.so`） |

> 注：DEX 中还声明了 `Offerwall`（3）、`Push`（3）、Google Billing（`zzbq`）与 `NativeOnCompleteListener`，但在 `libgame.so` 中无对应导出（或属第三方 SDK 内部），可直接忽略。

## 3. `libgame.so` 反向引用的 Java 类（`FindClass` 目标）

从 `libgame.so` 字符串表提取到以下 **10 个类名**，实现伪造 `JNIEnv::FindClass` 时应优先覆盖：

| 类名 | 预计用途 | 策略 |
| :--- | :--- | :--- |
| `com/com2us/wrapper/kernel/CWrapperKernel` | 内核回调/线程/事件 | **重点实现** |
| `com/com2us/wrapper/function/CResource` | **从 `assets/` 读取游戏资源** | **重点实现（接入 HarmonyOS `rawfile`）** |
| `com/com2us/wrapper/function/CFunction` | 设备信息、路径、音频、震动、弹窗、退出等平台功能 | **重点实现（音频先 stub）** |
| `com/com2us/wrapper/common/CCommonAPI` | 通用工具/存储路径 | **重点实现** |
| `com/com2us/wrapper/WrapperStatistics` | 统计打点 | stub 空实现 |
| `com/com2us/wrapper/WrapperUserDefined` | 游戏自定义回调（如存档路径/退出） | 按需实现 |
| `com/com2us/peppermint/HubBridge` | Hub 登录/云存档桥 | 离线 bypass |
| `com/com2us/module/manager/ModuleManager$SERVER_STATE` | 模块服务器状态枚举 | 返回离线/默认状态 |
| `java/io/FileDescriptor` | 文件描述符封装（如音频/资源 FD） | 最小 fake 对象 |
| `java/lang/String` | 字符串构造/UTF-8 转换 | 最小 fake 字符串对象 |

> 编写 fake `JNIEnv` 时，可打印每一个未实现的 `FindClass` / `GetMethodID` / `GetStaticMethodID` 调用（含类名、方法名、签名），即可快速按真实运行路径补齐，避免盲目实现未调用的接口。
