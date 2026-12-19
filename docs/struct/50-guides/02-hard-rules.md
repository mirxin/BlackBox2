# 02 全项目硬约束清单（最重要）

**这是全项目最重要的约束清单**：把散落在 `AGENTS.md`、`DEVELOPER.md`、`AGENTS_MEMORY.md`（§3.3 / §3.6 / §4 / §5）里的「必须 / 禁止」收敛到一处，按「规则 → 原因 → 违反后果」组织。动手改任何代码之前都应通读本篇；Code Review、排查崩溃（SIGABRT / SIGSEGV / SIGBUS）、改构建脚本、加插件、加 native 源文件时按图索骥。本篇是跨层专题，不替代分层文档，而是它们的前置门槛。

## 职责 / 定位

- 定位：全项目级「不可违背规则」清单，跨交付流程、Java 框架层、插件、构建、Native 运行期、已知风险六个面。
- 来源优先级：`AGENTS.md` / `DEVELOPER.md` 为仓库硬约定，`AGENTS_MEMORY.md` 为根因与踩坑知识库，源码为最终事实。
- 读法：每条都给出「规则 → 原因 → 违反后果」；「原因」是承重的，去掉它规则会显得武断。「违反后果」多为真实发生过的崩溃/失败，不是假设。

## 关键内容

### A. 交付约束（AGENTS.md）

| 规则 | 原因 | 违反后果 |
|---|---|---|
| **必须**只交付代码/文档，**不编译、不运行、不测试** | `AGENTS.md` 规定：完成任务仅需交付代码，不需要编译、运行、测试，开发者会手动完成这些内容 | 违反团队交付约定；agent 侧跑构建/测试在本仓库配置下还可能触发与本任务无关的失败 |
| 如需日志，**必须**交由开发者手动编译运行后发回 | 同上：`如果任务需要日志，交由开发者手动编译运行，开发者会手动将日志发回` | 自行编造日志或擅自跑构建，得到不可信结论 |
| 验证手段**必须**是静态检查（括号/引用/签名/编码/符号是否存在） | `AGENTS_MEMORY.md` §2：本任务的验证被定义为静态核对，符号存在性以 `libc.map.txt` 等为准 | 用「跑一下看看」代替静态核对，与交付约定冲突 |

### B. DEVELOPER.md 三条

| 规则 | 原因 | 违反后果 |
|---|---|---|
| **必须**同步修改 `Bcore/box-share/src/main/java/xin/micro/blackbox/PathRedirect.java` 与 `Bcore/box-native/src/main/jni/io/redirect.cpp`（及其映射真源 `Bcore/box-native/src/main/jni/io/redirect_map.cpp`）：路径映射只有两份真源 `redirect_map.cpp` 与 `PathRedirect.java`，改一边必须改另一边 | `PathRedirect.java` 是 `io/redirect.cpp` 的 Java 实现；`redirect_map.cpp:9-10` 注释写明「两边的映射分支必须同步修改，否则 Java 侧与 native 侧看到的路径不一致」 | Java 侧与 native 侧对同一路径映射出不同结果 → 访客文件访问错位、IO 重定向失效，排查极困难 |
| **禁止**在主项目（`Bcore`）内使用 lsplant（调试可临时用） | lsplant 是供**插件**使用的；`DEVELOPER.md` 写明在主项目内极其不建议(禁止)使用 | 把插件专用 Hook 引擎编进主项目，增加体积与冲突面，属明确禁止 |
| **必须**记住 native 用 vmproload 覆盖了 AndroidAPP 与原生 ELF 的直接执行，**有些进程里没有 java space** | `DEVELOPER.md` 第三条；vmpreload 会被加载进访客所有子进程（如 `ProcessBuilder` 起的 `ls -la /`），其中绝大多数没有 ART | 误以为「link 通道走 binder」「访客侧有 Java 代码」→ 设计出不存在的调用路径；这正是 link 通道只能走 socket 的根因（见 §F） |

### C. Java Proxy 硬规则（§3.3，全项目最容易踩、后果最重的一条）

**现象（错误串一字不差保留，`AGENTS_MEMORY.md:247-252`）**：

```
JNI DETECTED ERROR IN APPLICATION: the return type of CallIntMethodV does not match
int android.app.IActivityManager.getLaunchedFromUid(android.os.IBinder)
    in call to CallIntMethodV
    from int com.ola.star.codez.jni.X.r(java.lang.String, int)
```

之后必跟 `Runtime aborting...` → **SIGABRT / SIGSEGV**（第二段栈常在 `libvmpreload.so` 的 `box::Io::hooked_execve`）。同类问题的判据是日志出现 `the return type of CallXxxMethodV does not match`，换服务即换 `Xxx`。

**根因（ART 固有行为，不是本项目的 bug）**：

1. `Proxy` 生成类的 `ArtMethod.dex_method_index` 来自**接口**所在 dex（framework）；
2. 但 `ClassLinker::CreateProxyClass` 把代理类的 `SetDexCache()` 设为 **`java.lang.reflect.Proxy` 自己的 dex cache**（core-oj）；
3. `ArtMethod::GetShorty()` → `GetDexCache()->GetDexFile()->GetMethodShorty(dex_method_index)` **不 unwrap proxy** → 索引到无关方法 → shorty 首字符不是 `I` → `CheckMethodAndSig` 在**调用进入 Java 之前** abort；
4. 而 abort 文案里的 `PrettyMethod()` 会 `GetInterfaceMethodIfProxy()` 解包，打印出**正确**的 `int getLaunchedFromUid(...)`，所以日志看起来自相矛盾。

源码依据：`.tmp/aosp/{check_jni.cc,class_linker16.cc,art_method-inl16.h,art_method16.cc,proxy.cc}`。

| 规则 | 原因 | 违反后果 |
|---|---|---|
| **禁止**把 `java.lang.reflect.Proxy` 形式的接口对象交给 native/JNI 调用方：包括写进 `IActivityManagerSingleton`、`ServiceManager.sCache`、`queryLocalInterface()` 的返回值，或当作 AIDL 接口参数/字段跨进程/跨 JNI 传递 | `asBinder()` 是真 binder，但对象本身是 Proxy 壳；native 侧 `CallXxxMethodV` 会走上述 `GetShorty()` 错配 | `JNI DETECTED ERROR IN APPLICATION: the return type of CallIntMethodV does not match ...` → `Runtime aborting...` → SIGABRT/SIGSEGV，进程直接死 |
| **必须**用「dex 定义的真实类」做系统 AIDL 代理：`Xxx$Stub.asInterface(new Binder(...))`（或 `new Xxx$Stub.Proxy(binder)`）。**现行架构下这条由 `IPCThreadState::transact` 拦截自动满足** —— 调用方拿到的永远是系统原本那个 `Stub$Proxy`；只有 `ServiceConnectionStubX` / `ProviderCallBridge` 这类必须被序列化跨进程的对象才需要自己写真实 `Binder` 子类 | 真实类的方法索引与其 dex cache 一致，`GetShorty()` 不会错配 | 用 Proxy 壳替代即触发上一条的 abort |
| **只有**「纯 Java 调用方、且不会被 native 反射调用」的路径才可用 Java Proxy | native 反射是唯一触发条件；纯 Java 调用不经过 `CheckMethodAndSig` 这条路径 | 把「纯 Java 可用」误推广到「写进单例/sCache/queryLocalInterface」，等于埋一颗只在 native 调到时才炸的雷 |

**现行做法（全量 native binder 迁移完成后）**：

- **规则 C 已结构性满足**：拦截发生在 native 的 `IPCThreadState::transact` 上，调用方拿到的始终是
  系统原本那个真实 `Xxx$Stub$Proxy`，框架在 native 侧就地写好 reply 并返回 `NO_ERROR`。
  整条链路上**没有** `java.lang.reflect.Proxy` 对象需要规避 —— 不是靠编码纪律，是靠架构。
  见 [30-native/10-binder-interception.md](../30-native/10-binder-interception.md)。
- **写新服务 hook 的方式**：`public final class XxxStub { public static void register() }` +
  `NativeBinderRegistry.register(new Interface(DESCRIPTOR, interfaceClass, hooks[, outParams]))`，
  由 `hook/binder/NativeBinderInterceptors.install()` 统一调起。**不要**再造代理对象、
  不要 `addInjector`、不要写 `ServiceManager.sCache`。
- **仍然是「真实 Binder 子类」的两处**（因为对象必须被序列化跨进程，不能是 Proxy）：
  `delegate/ServiceConnectionStubX`（`IServiceConnection.Stub` 真实子类）与
  `proxies/context/providers/ProviderCallBridge`（`extends Binder`，由
  `ContentProviderNative.asInterface` 包出真实 `ContentProviderProxy`）。它们符合规则 2。
- **已删除**（相关的旧「修复模板」全部作废）：`InvocationBridgeBinder`、`ClassInvocationStub`、
  `BinderInvocationStub`、`BinderInvocationStubX`、`BinderProxy`、`MethodHook`、`hook/base/**`、
  `proxies/libcore/OsStub`、`proxies/vm/WindowManagerStub`、
  `proxies/context/providers/VContentProvider`、`hook/delegate/ServiceConnectionDelegate`、
  mirror 的 `IServiceConnectionBaklava` / `IServiceConnectionO`、`PluginEvent.ON_PREPARE_PROXY`。
  旧做法（`InvocationBridgeBinder` 在 `onTransact` 里 `enforceInterface` + `decodeArgs` +
  `ClassInvocationStub.invoke` + 回写 / 未命中 `forward()`，`ActivityManagerStub` 与
  `ActivityTaskManagerStub` 覆写 `createProxyInvocation()` 暴露 `Xxx$Stub$Proxy`）
  只作历史记录，**不能照着写新代码**。

### D. 插件三铁律（§3.6）

| 规则 | 原因 | 违反后果 |
|---|---|---|
| **必须**让插件对 `BlackBoxPlugin` 等接口依赖只用 `compileOnly` | 否则 `BlackBoxPlugin` 接口被重复打包进插件 zip，宿主与插件各一份 Class，`instanceof` / `isAssignableFrom` 失败 | 插件加载时类型校验不通过，被静默忽略（日志 `Ignoring invalid plugin archive` 或 `Plugin declined loading`） |
| **禁止**给插件开混淆 | `boxplugin.json` 的 `clientEntryClass` / `mainEntryClass` / `serviceEntryClass` 是字符串反射加载（`DexClassLoader.loadClass(entryClassName)`），混淆会改名 | `loadClass` 找不到类 → 插件加载失败 |
| **必须**让 `boxplugin.json` 的 `id` 等于 zip 文件名 | `PluginManager.readDescriptor`（`Bcore/box-client/src/main/java/xin/micro/blackbox/client/plugins/PluginManager.java:377`，`private static PluginDescriptor readDescriptor(File archive, String expectedId, boolean enabled)`）在 `:399` 校验 `if (!expectedId.equals(id) || !isValidId(id)) throw new IOException("Plugin ID must match archive filename: " + expectedId)`；`isValidId=[A-Za-z][A-Za-z0-9_.-]*` | 抛 `IOException` → 插件被静默忽略 |
| **必须**通过 `apiVersion == API_VERSION` 硬校验 | `PluginManager.API_VERSION = 2`（`Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/PluginManager.java`），`readDescriptor` 里 `if (apiVersion != API_VERSION) throw`；api2 只提供「加载 + 事件回调 + 界面注册」，没有「读内存/下 hook」宿主 API，插件要 hook 自己用 lsplant/Dobby | 版本不符直接拒绝加载（api1 老插件必须重新打包） |
| **必须**填齐六个必填字段 + 至少一个入口 | `readDescriptor` 逐项 `requireInteger` / `requireString`：`apiVersion` / `id` / `name` / `description` / `versionCode` / `dex`；另有三个**可空**入口 `clientEntryClass` / `mainEntryClass` / `serviceEntryClass`，至少一个非空 | 少一个或类型不对抛 `IOException`，插件被静默忽略；三个入口全空也拒绝 |
| 启用/禁用**只能**改文件名（`DISABLED_SUFFIX = ".disable"`，`PluginManager.java:78`） | 没有状态文件，状态由文件名推导（`resolveId` / `isEnabledArchive`）：`<id>.zip` ↔ `<id>.zip.disable`；`getInstalledPlugins` 两种后缀都扫，`loadPlugins` 只扫 `.zip`，`syncInstalledPlugins` 不把 `.zip.disable` 同步进 cache 并清理残留 | 自造状态文件/数据库不会生效；禁用后重启虚拟应用才不生效，禁用前已运行进程不卸载 |
| 插件 `onEvent` **不在主线程**，随 hook 点走；没有 unload | `LOADED_PLUGINS` 只增不减，`removePlugin` 只删磁盘文件；`AFTER_APPLICATION_CREATE` 第三参数是 guest Application | 在插件里做主线程 UI 操作会崩；以为能卸载/热更会误判行为 |
| 插件 `Class.forName` 访客类**必须**用 guest Application 的 `getClassLoader()` | 插件父加载器是宿主，看不到访客 APK | `ClassNotFoundException` |

### E. 构建约束（§2 / §4）

| 规则 | 原因 | 违反后果 |
|---|---|---|
| **必须**用 Java 21（`options.release = 21`，根 `build.gradle:23`）；**禁止**用 `java.util.function.*` / `Stream` / `List.of` | `minSdk 23` 且全项目**未开 core library desugaring**；`AGENTS_MEMORY.md` §2 | 低版本设备 `NoClassDefFoundError` / 编译期不报错但运行崩；需函数式参数时类内自定义 `interface` |
| **必须**遵守 Java 命名规范：字段/局部变量/参数小驼峰且**无 `m`/`s` 前缀**；连续大写缩写折叠（`getVPid`→`getVpid`、`userID`→`userId`）；**`native` 方法一律 `native_` 前缀**；**禁止**改 `Bcore/android-mirror` 的 `m*` 字段名与真机字段的 dot 访问 | `AGENTS_MEMORY.md` §2 命名规范条：`native` 方法名里的 `_` 在 JNI 符号里编码成 `_1`，且全仓**没有** `RegisterNatives`，只靠 `Java_*` 符号名匹配；mirror 的字段名是 `RefClass`/`RefObject` 的反射目标（`cls.getDeclaredField(field.getName())`），改名即取不到真机成员 | 漏改 C++ 符号 → `UnsatisfiedLinkError`；改 mirror 字段名 → 反射全部失败，hook 静默失效 |
| **禁止**改 `binst.sh` 与 `plugins/*-build-push.sh` 本地脚本 | 属开发者本地工具，默认不要动 | 破坏开发者本地构建/运行流程 |
| **必须**在新增 native `.cpp` 时同步改 CMake 显式源文件列表（`BOX_HOOK_SOURCES` / `BOX_IO_SOURCES` / `BOX_HIDE_SOURCES` / `BOX_SYSCALL_SOURCES` / `BOX_CRC_SOURCES` / `BOX_LINK_SOURCES` / `BOX_PRELOAD_SOURCES`，`AGENTS_MEMORY.md:481-483`） | CMake 用显式列举，不 glob；`libvmpreload.so` = hook+io+hide+syscall+crc+link+preload 全量 | 链接期 `undefined reference`（新文件根本没编进去） |
| **必须**把 `_GNU_SOURCE` 写在 `target_compile_definitions`，不能只写进 `prefix.h` | 15 个 TU 自己 `#define _GNU_SOURCE` 带 `#ifndef` 守卫；命令行没有 `-D_GNU_SOURCE` 时宏状态与 PCH 不符 | clang **静默丢弃 PCH**，编译照常成功只是没加速，构建性能白白退化且不易察觉 |
| **必须**在 `app/build.gradle` 的 `packagingOptions.jniLibs` 同时 `pickFirsts.add('**/libbytehook.so')` 与 `pickFirsts.add('**/libshadowhook.so')`（`:57-66`，另有 `**/libc++_shared.so`） | 两个 AAR 把同一 ELF 装两份（`jni/<abi>/*.so` strip 过 与 `prefab/.../*.so` 带 debug_info，BuildID 相同），AGP `copyDebugJniLibsProjectOnly` 复制后撞 `"2 files found with path 'lib/arm64-v8a/lib….so'"`；AGP 9 的 `pickFirsts` 是只读 Set 无 setter，必须用 `.add()` | 合并 jniLibs 失败，构建中断；改用 `packaging{excludes}` 会误删真库 |
| **必须**在新增任何注入库时改 `LinkEncapsulation` 的四份名单（`HIDDEN_LIBRARIES` / `SELF_LIBRARIES` / `SHIM_LIBRARIES` / `OWNED_DIRECTORIES`，见 `AGENTS_MEMORY.md` §4.7） | 四份表分别负责「maps/枚举隐藏」「识别自身」「exec 解包」「自有目录排除」，由 link service 统一下发；`libbytehook.so` 的 `DT_NEEDED` 含 `libshadowhook.so`，两者必须落同一目录 | 漏一处 → 访客 `LD_PRELOAD` 解析依赖失败 `exit 127`，或注入库在 maps 里暴露，或 PLT 腿给自己打补丁 |
| 仓库声明**必须**收敛到 `settings.gradle` 的 `dependencyResolutionManagement` `PREFER_SETTINGS`（aliyun 镜像优先）；`buildscript{}` 仓库不能搬 | `settings.gradle:26-29` `PREFER_SETTINGS`，`:34-36` aliyun(google/central/public) 优先，`:37-39` `google()`/`mavenCentral()`/`jitpack`；`buildscript{}` 解析的是构建脚本自身 classpath | 依赖解析走非预期仓库/被降级，构建不可复现 |
| **禁止**把已删除的 `org.gradle.configureondemand=true` 加回 `gradle.properties` | 与配置缓存不兼容且切碎 task graph（`gradle.properties:35-36`） | 配置缓存失效、与 `parallel` 相互拖累 |
| `box-plugins/gradle/package-plugin.gradle` 的 `doLast` **禁止**访问 `project.*`；`dependsOn` 的 `tasks.named('assembleRelease')` **必须**留在 `tasks.register` 配置闭包内 | 配置缓存违规；否则 `"Task with name 'assembleRelease' not found in project ':plugin-boxdebug'"` | 配置缓存报错 / 插件打包任务找不到 |
| `viewBinding=true` **必须**留（`app/build.gradle:48-53`）；关掉的 `buildFeatures` 按需保持：`app buildConfig=false`、`Bcore aidl=false/buildConfig=false`、`Bcore/box-client aidl=false`、`Bcore/box-share aidl=true`、`Bcore/android-mirror aidl=true` | `dataBindingGenBaseClassesDebug` 1.3s 不是 databinding，无布局用 `<layout>` 根标签但 task 消不掉；`Bcore` 下 0 个 `.aidl` 所以关 aidl | 删 `viewBinding` 会让 `dataBindingGenBaseClasses` 仍跑但绑定类生成异常；乱开 `aidl` 会引入空 task |
| R8 规则**只留两份**：`gradle/consumer-rules.pro` + `app/proguard-rules.pro`（8 行）；5 个库模块统一挂 `consumerProguardFiles`；`app` release 是**唯一** `minifyEnabled true` | `gradle/consumer-rules.pro` 当前实测 64 行（含空行注释，`0.9.7-W` 前 33 行）；`app/proguard-rules.pro` 实测 8 行；JNI 全仓只有两处 `FindClass`（`xin/micro/blackbox/client/VMCore` 与 `android/os/Build`），0.8.21 起 `consumer-rules.pro` 有 native link 段 keep `LinkNative`/`LinkManager`/`BLinkManagerService`/`ILinkManager*` | 新增/重命名规则文件、给库模块单独开 `minifyEnabled`、或删掉 `consumer-rules.pro` 的 link 段 → R8 改名后 `FindClass`/`GetMethodID` 失败，release 必崩 |
| 改插件包名**必须**同步四处：`namespace` / java 包目录 / `boxplugin.json` 的 `*EntryClass` / JNI 符号 | `AGENTS_MEMORY.md` §2.1；插件产物是 zip（含 `boxplugin.json` + `classes.dex` + `lib/arm64-v8a/*.so`）不是 APK | 类名/JNI 符号对不上，插件加载或 native 调用失败 |

### F. Native 运行期铁律（§4，选最关键）

| 规则 | 原因 | 违反后果 |
|---|---|---|
| **必须**让 hide 只改「别人看到的视图」，**绝不**碰真实内存布局 | 任何改映射拓扑（VMA 数量/边界/文件后备）的动作都是破坏性隐藏、默认关闭；会让按 maps 工作的扫描器看到自相矛盾地址空间（历史注释 `//会有严重问题`） | 真实布局被改 → 自身/扫描器地址空间不一致 → 难以定位的崩溃；`kHideAllFeatures`(=full) 才是旧行为含 VMA 合并+内存换页+整条删模块 |
| **必须**让 `map_hider` 过滤器在 read 热路径**无锁、不阻塞、不可再调 libc read**；**必须** fail-open | `handle_line` 包 `handle_line_guarded` try/catch，转换失败标 `broken` 原样交回（`mark_broken` 只 LOGW 一次）；宁可漏隐藏不能少字节（少字节让解析器读半行/错位 maps）；关掉也要把欠的字节交完（`g_enabled==false` 不能直接 `passthrough_read`，走 `drain_or_passthrough()`）；read 任何分支不许返回 0 冒充 EOF；被丢弃行同样要 `flush_pending()` | 在热路径取锁/重入 libc read → 死锁或递归；fail-close / 少字节 → maps 解析错位、应用崩溃 |
| **必须**遵守 `map_hider` 锁序铁律（注释写死别动，`AGENTS_MEMORY.md:855-857`）：`classify_fd` 用裸 `readlinkat`；`lookup_stream` 不取锁；向内核发 `read` 必须在锁外；`release_stream` 的 `delete` 在锁外 | 否则 ART CMC GC 的 userfaultfd 缺页路径发生**锁序反转** | `"userfaultfd: MOVE ioctl seems unsupported: Connection timed out"` → **SIGBUS**（与 §5.5-4.3 的全量插桩崩溃是独立第二诱因） |
| **必须**按「几百 KB」算栈预算，不按 8MB | 访客任意线程都可能进 hook：Kotlin 协程 worker 默认栈 1MB 级以下、Binder 线程、`Runtime.exec` 的 vfork 子进程复用调用线程栈；`hooks_exec.cpp` 曾声明 ≈90KB 定长数组在 `DefaultDispatcher-worker` 撞 guard 崩 `SEGV_ACCERR`（`x29-sp=0x15a30=88,624 B`，故障地址 `sp+0x120`） | 大栈缓冲 → 小栈线程栈溢出崩溃 |
| 大缓冲**必须**放 `.bss`（配原子单飞，vfork 子与父共享地址空间不能用会把父线程一起卡死的锁）；0.8.4-W 起 io/syscall 剩余大栈缓冲**全改 `thread_local`** | 三理由：①都不重入 ②vfork 子与调用线程共享 TLS 但父挂起无并发写 ③不需新锁；`io/hooks_temp.cpp` 唯一 `TemplateScratch::in_use` 防重入（直接放弃映射透传原模板） | 用线程锁保护 .bss 在 vfork 场景把父线程一起卡死；栈上放大数组即上一条崩溃 |
| link 通道**禁止**在 socket 读线程里对同一连接发同步请求（如 `kSockRegister` 里调 `push_*_to`）；配置/隐藏名单**必须**随注册回包一起返回 | 回包没人读，必然等满 **800ms 超时** | `"link-sock: request 1 to pid X timed out"` 每 800ms 刷一次、无限重连 |
| link 客户端读线程**必须**在发注册请求之前启动（`start_reader` 排 `client_register` 前） | 否则注册请求发出后无人读回包 | 同上超时刷屏、无限重连 |
| link **必须**固定取锁顺序 `mutex→region_mutex`，且任何回调 Java 的函数（`config_for` / `resolve_client`）**必须锁外调** | 这两个函数内部会再取同一 mutex 并进 `BProcessManager` 自己的锁，持锁必自锁；`service_set_remote_config` 拆「锁内抓快照→锁外算配置→锁内写回→锁外推送」四步 | 自锁 / 死锁 |
| link `Connection` **必须**用引用计数 `refs`，**不用** `unique_ptr` | 读线程停在 `poll(conn->fd)`，另一线程删对象 = UAF；`find_connection` 返回值已 retain，用完 `release_connection`，关闭走 `close_connection` 回调 `peer_gone`，别直接 `close(fd)` | Use-After-Free 崩溃 |
| link **必须**在 fork 子进程重建全部客户端状态 | fork 只复制调用线程，连接线程不存在但 `ClientState::thread_started` 被继承成 `true` → `client_start()` 直接 `return true` 永不建线程（症状 `ps` 有 pid 但注册表没有）；解法 `pthread_atfork(nullptr,nullptr,on_fork_child)` 换新 `ClientState` 拷 `seed/dispatch/on_registered/running`、`seed.pid=getpid()`、继承 fd 直接 `close()`、`forked=true` 让连接线程先 `usleep(150ms)`，加 `client_state()`/`state()` 按 `getpid()` 惰性兜底；两条都**绝不能** lock 旧状态互斥锁（旧锁可能被已消失线程持有永久卡死） | 子进程 link 永久失联；锁旧互斥锁则子进程启动即卡死 |
| link service 侧源码**必须**留在 `Bcore/src/main/jni/link/`（0.8.21 后目录约定，§5-14） | `link_service.*`（`class box::LinkService`）/ `link_ancestry.*`（`class box::Ancestry`）只编进 `libbmlink.so`；`box-native` 的 `link/` 只放访客侧与两端共用源码；放回去 `Bcore/src/main/jni/CMakeLists.txt` 的 `target_include_directories`（现为 2 根）解析不到 `link/link_service.h`，反过来把两端共用的 `link/link.h` 与 `link_socket.cpp` / `link_shm.cpp` / `link_registry.cpp` 搬宿主会让 `libvmpreload.so` 断供（注：`link_protocol.h` / `link_wire.h` / `link_shm.h` / `link_socket.h` / `link_registry.h` 已全部并入 `link/link.h`） | 编译期找不到头文件 / `libvmpreload.so` 链接断供 |
| syscall **只插桩「现在就有消费者」的号** | d89ec25..1783807 区间闪退根因 = svc 全量插桩改写应用 SO 代码字节；决定性证据 Mod 日志 `"E Mod_Menu: ProcessPurchase signature-call AOB expected 1 match, found 0"`（Mod 在 `libil2cpp.so` 按字节特征 AOB 扫描期望命中 1 实际 0）；改写者 `syscall_hook.cpp:hook_syscall_site` 全量给每个 svc #0 装 `DobbyInstrument`（含 -1 站点），Dobby 写跳板分支 → 特征扫描失败 → patch 落错位置 → 数秒后 SIGSEGV；已修「按消费者选择」（`syscall/syscall_hook.cpp:291` 的 `hook_syscall_site()` 只给 `g_intercepted_syscalls` 位图里有的号装站点，`-1` 默认跳过；`Syscall::preload_init()` 里 `any_intercepted_syscall()` 为假时整条扫描链路直接 return）。全量插桩的 `instrument_all_sites_enabled()` 开关**已彻底删除**，没有回头路。**注意**：`Syscall::Hooks::install_hooks()`（`syscall/hooks.cpp:12`）现在确实会无条件 `mark_syscall_intercepted(__NR_mprotect)` —— 那是编译期常量 `kAllExecutiveMemSyscallHook = true` 的固定行为，只影响 libc 的 `mprotect` 函数入口与 svc 位图登记，**不会**去扫描/改写应用 SO 的 svc 站点 | 全量插桩改字节 → Mod/游戏 AOB 扫描 `"expected 1 match, found 0"` → **SIGSEGV** |
| preload 的 registry/mutex **必须**放堆上且**永不析构** | 本库 LD_PRELOAD 进访客后 `__cxa_finalize` 在 fork 父子进程各跑一遍 | bionic FORTIFY `"pthread_mutex_destroy called on a destroyed mutex"` → 访客**退出码 134** |
| `hooked_execve` 的 `inject_guest` **必须**把「本进程是虚拟进程」算进去 | 判据 `program_is_guest || interpreter_is_guest || virtual_process`（`exec/hooks_exec.cpp:247`） | 子进程没被识别为访客 → 不注入 preload → 重定向/hide 全失效 |
| `exec` 链**必须**丢弃调用方旧 `BOX_VPID` 值 | bionic `getenv` 取第一个匹配项，不丢旧值会盖住新下发的值（`exec/exec_env.cpp` 的 `entry_name_is(..., kVpidEnvName)` 过滤） | 子进程拿错 vpid |

> 补充：**link 通道为什么没有 binder**（`AGENTS_MEMORY.md:1105`）——native 当服务端的第一个 `AIBinder*` 只能来自 `AIBinder_fromJavaBinder`（要 ART）或 servicemanager 注册（应用域没有 SELinux 权限）；binder 句柄不能经 `SCM_RIGHTS` 传；fork 继承 `/dev/binder` 因 `binder_proc` per-open 不可复用；而 vmpreload 被加载进访客所有子进程绝大多数没有 ART。所以只有 socket（AF_UNIX `SOCK_SEQPACKET` 抽象命名空间 `\0blackbox.link.<uid>`，只由 `getuid()` 推导、不需任何环境变量）能全覆盖，客户端不需要任何 Java 代码或环境变量。访客侧没有任何 Java 代码。

### G. 已知风险速查（§5）

| 风险 / 规则 | 原因（机制） | 现状 / 违反后果 |
|---|---|---|
| ~~`BinderInvocationStub` 仍被约 60 个次要服务继承~~ **已消除** | 全量 native binder 迁移完成：62 个服务 stub 全部改成 `register()` + `NativeBinderRegistry`，`BinderInvocationStub` / `ClassInvocationStub` / `BinderInvocationStubX` / `InvocationBridgeBinder` / `BinderProxy` / `MethodHook` 与 `hook/base/**` 全部删除 | 项目里已不存在 `java.lang.reflect.Proxy` 形式的接口对象，§C 的 abort 链路不再成立。**新增服务时**仍必须走 `register()` 范式（见 `30-native/10-binder-interception.md` 与 `proxies/pm/PackageManagerStub`），别把 Proxy 写法带回来 |
| 重复安装同一 `(symbol, callee)` **不去重** | `box::Hook::install()` 直接返回 `bool`，没有安装记录表（曾声称的 `g_install_records` 从未存在，`InstallResult` 的 `duplicate`/`conflict` 已删除） | 会静默再登记一条 ByteHook 任务（不改 GOT，只在回调报 `GOT_VERIFY` 失败）；当前 io 表无重复项，**别以为去重已生效** |
| release 首次真正走 R8（0.8.00）**需回归** | 首次启用混淆，多处字符串反射/JNI 查找 | 必测：宿主启动、插件加载（`boxplugin.json *EntryClass`）、`StubActivity`/`Service`/`ContentProvider` 跳转、mirror 层取隐藏 API、app 自定义 View inflate |
| io hook 表 79 → 100 条**未经真机回归** | 扩张后未验证 | 重点看 `mount`/`chroot`/`quota`、`mktemp` 家族、`scandir` 自实现、`statvfs` 字段转换 |
| Dobby 把目标页强制改成 `r-x` **且不还原** | `code-patch-tool-posix.cc::DobbyCodePatch` 两次 `mprotect` 返回值都不检查、`return kMemoryOperationSuccess` 恒定成功；原本 `rwx` 页（JIT/自解压 stub/Mod direct-patch）降权后自写 SIGSEGV；ShadowHook arm64 把函数入口页 `mprotect` 成 `rwxp` 且从不还原 | **必须**用 `restore_code_pages_strict()`（0.8.9 追加，cd8d66a）：无条件对每页 `mprotect` 回 capture 记录的权限（`restore_code_pages` 只补原本含 `PROT_WRITE` 的页）；`syscall/syscall_scan.cpp` 的 `Syscall::capture_code_pages`（`:959`）/ `Syscall::restore_code_pages`（`:995`）/ `Syscall::restore_code_pages_strict`（`:1013`）在 `DobbyInstrument` 之后立刻调用（失败路径也恢复）；`hook/hook_backend.cpp` 的 `patch_inline_entry()`（`:87`）在 kShadowhook 腿补丁前 `Syscall::capture_code_pages(target, 16, pages, 2)`（`:93`）、补丁后无论成败 `Syscall::restore_code_pages_strict()`（`:100`）；分支写在 `if constexpr (Hook::kInlineFramework == Hook::InlineFramework::kShadowhook)` 里，因为后端选择现在是**编译期常量** |
| `ComponentInfo.applicationInfo` **绝对不能为 null**，用 `shareComponentApplicationInfo()` | `PackageInfo` 过 AIDL `writeTypedArray` 逐个 `ComponentInfo.writeToParcel` 第一句 `applicationInfo.writeToParcel(dest,flags)`，android-5.1.1 到 android-37.0 无一版本判空；0.7.14(c4deefd) `stripComponentApplicationInfo()` 置 null 压体积 → 任何带 `GET_ACTIVITIES`/`GET_RECEIVERS`/`GET_SERVICES` 的 `getPackageInfo` 服务端序列化 NPE → `Binder.execTransact` 捕获 `reply.writeException(e)` → 客户端 `readException()` 构造成同名 NPE 栈顶 `Parcel.createExceptionOrNull`（实测 `com.netease.androidcrashhandler.util.CUtil.getVersionName` 杀 Minecraft PE 启动） | 现行做法：所有组件 `applicationInfo` 指向 `PackageInfo.applicationInfo` **同一实例**；Android 11(API30)+ `ApplicationInfo.writeToParcel` 首行 `dest.maybeWriteSquashed(this)`（`PackageInfo` 开头 `allowSquashing()`）把 2098 份压成 1 份+每份 4 字节回指；API23~29 无 squash 退化整份写（与 AOSP `generateActivityInfo` 一致，不崩）；**别再引入** ①置 null（必崩）②每组件 `new ApplicationInfo`（squash 按实例身份去重，新实例等于没去重，体积回 2.9MB）③依赖 `equals/hashCode` 去重（这几个类没重写）。残留：API23~29 极端包可能撞 1MB binder 限制 `FAILED BINDER TRANSACTION`，**不能**再用「置 null 换体积」修 |
| 根 `.gitignore` 与 `Bcore/.gitignore` 第一行是 `"@@ -0,0 +1,84 @@"`（patch 残留）**别删** | 一次 patch 应用残留 diff 头被当文件内容提交，只被当成一条无意义忽略模式，不影响构建 | 编辑时别把这行当分隔符删掉后顺手重构；改动越少越好 |
| `Bcore/bin/` 是**被忽略的旧源码副本** | 被 `bin/` 规则忽略，里面还有早已不存在的 `pine-core` 模块和老版 `consumer-rules.pro`；真源码在 `Bcore/` 下同名模块 | grep/glob 命中一律当噪音忽略，别照它改代码 |

## 硬约束 / 陷阱（速查索引）

改代码前按改动面对号入座：

- 改 Hook / Proxy / 写单例或 `queryLocalInterface()` → **§C**（先会背错误串）。
- 加/改插件 → **§D**（三铁律 + `apiVersion` + 七字段 + `.disable`）。
- 改 `*.gradle` / CMake / 新增 `.cpp` / 注入库 / 混淆 → **§E**；改 Java 命名或 `native` 方法名 → **§E**（JNI 符号要同步）。
- 改 native `hide` / `map_hider` / `link` / `syscall` / `exec` / `preload` → **§F**。
- 排查崩溃/回归/体积问题 → **§G**。
- 任何提交 → **§A**（不编译/运行/测试）、**§B**（路径映射双写、lsplant、java space）。

## 相关文件 / 延伸阅读

- 同目录：[README.md](./README.md)、[01-launch-flow.md](./01-launch-flow.md)、[03-config-and-env.md](./03-config-and-env.md)
- 分层文档：[20-java/03-hook-framework.md](../20-java/03-hook-framework.md)、[30-native/README.md](../30-native/README.md)、[10-modules/plugins.md](../10-modules/plugins.md)、[40-plugins/README.md](../40-plugins/README.md)、[00-overview/04-build-and-deps.md](../00-overview/04-build-and-deps.md)
- 仓库根：DEVELOPER.md（[../../../DEVELOPER.md](../../../DEVELOPER.md)）、AGENTS_MEMORY.md（[../../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md)，§3.3 / §3.6 / §4 / §5 / §7）、AGENTS.md（[../../../AGENTS.md](../../../AGENTS.md)）、gradle.properties（[../../../gradle.properties](../../../gradle.properties)）
- 设计文档：docs/link.md（[../../link.md](../../link.md)）
