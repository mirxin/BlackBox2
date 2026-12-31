## 0. 项目与硬性约束
- **BlackBox**：Android 应用虚拟化/多开框架（VirtualApp 风格、深度自研）。宿主包名 `xin.micro.blackboxa64`，`namespace = xin.micro.blackboxa`；访客 APK 以“免安装”方式运行在宿主进程的子进程中。纯 Java + C11 native，**只支持 arm64-v8a**。
- **协作硬性约束**：只交付代码，不编译/运行/测试；验证 = 静态检查。**未经授权禁止 adb**。
- **DEVELOPER 三条**：`PathRedirect.java` 与 `io/redirect.c` 逻辑必须同步；lsplant 仅限插件（唯一在 `plugin-xposed`，规则无例外）；native 覆盖原生 ELF 执行、部分进程没有 Java 空间；时刻清理淘汰代码、不向后兼容。
- **Java 命名**：字段/局部变量/参数一律小驼峰、无 `m`/`s` 前缀；连续大写缩写折叠成小驼峰（`getVPid`→`getVpid` 等），但 `V` 视为独立大写；native 方法加 `native_` 前缀并同步 C 侧 `Java_*` 符号；`android-mirror` 的 `m*` 字段**绝不能改**；AIDL `I*`、常量、外部 API 不改名。
- `minSdk 23` 且无 core library desugaring → 禁用 `java.util.function.*`、Stream、`List.of` 等。
- 插件 Gradle 路径平铺：`./gradlew :plugin-xxx:packagePlugin`（`settings.gradle` 用 `projectDir` 重定向）。

## 1. 模块结构
- `app/` 宿主 UI + 插件管理（`PluginManagerActivity` / `PluginUiActivity`）。
- `Bcore/src/`：`BlackBoxCore`、server 服务端、宿主 `libbmlink.so`（含 service 专属 `link_service` / `link_ancestry`）。
- `Bcore/box-client/`：hook 框架 + 50 个 `proxies/` 目录 + delegate/fixer/provider/env/stub/plugins 事件派发。
- `Bcore/box-share/`：`BEnvironmentX`、`PathRedirect`、实体、26 个 AIDL、`plugins/` 插件 ABI、`ProcessCore` 等。
- `Bcore/box-native/`：native（config/hook/common/io/exec/hide/syscall/crc/link/lsplant，每目录一个 `<模块>.h`）+ `xDL/` + Dobby 等 vendored。
- `Bcore/android-mirror/` 隐藏 API 镜像；`Bcore/lib-lsplant/` 仅插件用；`plugins/` 含 `plugin-kirito`、`plugin-boxdebug`（包名 `com.boxdebug` 不改）、`plugin-example`、`plugin-xposed`、`plugin-cfxf`。
- `gradle/plugin-common.gradle` 统一插件构建；`gradle/package-plugin.gradle`；`consumer-rules.pro` 是唯一 R8 规则。

## 2. 插件系统
- ABI 七类位于 `box-share/.../share/plugins/`：`BlackBoxPlugin`（`boolean onLoad(PluginApi)` + `onEvent`）、`PluginApi`、`PluginDescriptor`、`PluginEvent`、`PluginManager`、`PluginUiPage`、`PluginHost`。
- **API_VERSION = 2 是硬性校验**，旧 api1 已不兼容；`boxplugin.json` 必填 6 字段，三个入口 `clientEntryClass`/`mainEntryClass`/`serviceEntryClass` 至少一个；**id 必须等于 zip 文件名**；产物是 zip（`boxplugin.json` + `classes.dex` + `lib/arm64-v8a/*.so`）。
- 依赖只能 `compileOnly` 引 box-share/box-client/box-native；**不能开启混淆**；新增插件必须同时写 `settings.gradle` 的 `include` 与 `projectDir`。
- 加载点唯一：`ProcessCore.init(Context)`（Main 同步同步并加载、Server 直接加载、BAppClient 延迟到第一次 `dispatchEvent`，因早于 `VMCore.load()`）。
- 三进程入口按 `ProcessType` 只加载对应一个；id 不合法/缺必填/入口全空即静默忽略。启用/禁用 = 重命名 `.zip` ↔ `.zip.disable`，无状态文件；**没有卸载**，`LOADED_PLUGINS` 只增不减。
- 持久化目录 `<cache>/plugin-data/<id>/`（`getPluginDataDir()`），解压目录 `<cache>/<id>` 每次升级删除不能写配置。
- 首次启动自动安装 `app/src/main/assets/plugins/*.zip`：`BundledPluginInstaller` 在 `WelcomeActivity.onCreate` 调 `PluginManager.importPlugin`，已存在同 id 跳过、assets 无 zip 不置完成标记；本次新装且声明 `mainEntryClass` 的插件弹框提示重启（仅 app 模块改动）。
- 事件：`ON_MAIN_PROCESS_INIT`、`ON_SERVICE_INIT`、`ON_CLIENT_INIT`、`ON_CLIENT_BIND_APPLICATION`、`BEFORE_APPLICATION_CREATE`（`makeApplication` 之前，参数含访客 ClassLoader + ApplicationInfo，是装 Xposed/ hook 框架的唯一正确时机）、`AFTER_APPLICATION_CREATE`。`onEvent` 不在主线程，插件异常只被吞并记日志。
- 插件 UI 纯代码 View（zip 无 res）；`ControlApiReceiver` 命令入口：`install_plugin/remove_plugin/enable_plugin/disable_plugin/set_plugin_enabled/list_plugins/ping/help`；`-n` 必须写全限定类名（namespace ≠ applicationId，短写会静默丢失）；接收器清单权限 `android.permission.DUMP`；结果走有序广播 `setResult*`，并落盘 `control-api/{last.json,history.log,delivery.log,startup.log}`；`ping` 是故障分界。隐式广播可能被后台策略拦截，推荐 `-n` 全限定组件。

## 3. Java 侧
- 进程：宿主主进程 + `:p0/:p1…`（`BAppClient` 访客）+ `:black`（Server）。身份只有 `vpid`/`parentVpid`/`vuid`/`userId`（无 uid/baseVUid/token）；主进程 vpid 占 stub 槽位并进 `processMap`，子孙从 `CHILD_VPID_START=100` 起只进 `pidsSelfLocked`；`onLinkClientGone` 仅在进程真没了时回收。
- 初始化顺序（`BlackBoxCore`）：`HiddenApiBypass.addHiddenApiExemptions("")` → `ProcessCore.init` → `DaemonService.start`（所有进程，须早于 HookManager.init）→ Server `LinkEncapsulation.init` / BAppClient `ClientMain.init` + `HookManager.init` → `doCreate` 三分支。
- HookManager：第一句 `NativeBinderInterceptors.install()`；只保留 6 个非 binder 注入器（`HCallbackStub`/`AppInstrumentation`/`PermissionCacheCompat`/`LockSettingsStub`/`SystemUpdateStub`/`WifiScannerStub`）；`injectAll` 单条失败不中断。
- **Binder 拦截（0.9.35+）**：native inline hook `IPCThreadState::transact`（只编进 `libvmcore.so`，`force_inline`），在事务进 binder 驱动前就地解析并写 reply，**没有 reflect.Proxy**。Java 侧：`NativeBinderRegistry`（128 表，`Interface(descriptor, interfaceClass, hooks, outParams)`）、`NativeBinderInterceptor`、`NativeCalls`（ask-real 唯一入口）。62 个服务 stub 统一 `public final class XxxStub { public static void register() }` 由 `NativeBinderInterceptors.install()` 接线。
- **CheckJNI 硬性约束**：绝不要把 `java.lang.reflect.Proxy` 交给 native/JNI（`GetDexCache` 不同源必 abort）；跨 JNI 需真实 `Stub.asInterface(new Binder())`。
- **BinderMethodHook 唯一基类**：只有 `beforeHook(Object[])`、无 afterHook；`returnsNullResult()` 区分“不拦截”与“拦并返回 null”（void 截断型必须 true，ask-real null 结果也须 true）；方法名靠 ThreadLocal 按实例一方法。
- **AidlParcelCodec 编解码铁律**：`writeTypedObject` 带 presence int，`writeBundle` 长度前缀无 presence；`writeInterfaceToken` 头 3 int + String16 描述符；CharSequence 走 `TextUtils.writeToParcel`/`CHAR_SEQUENCE_CREATOR`（非 String）；AIDL 泛型 `Map<K,V>` 不是 `writeHashMap`（长度 + 逐项 writeString(key) + 按 V 声明类型编码 value）；返回值/out Parcelable 一律带 `PARCELABLE_WRITE_RETURN_VALUE`；`AttributionSource` 用 `AttributionSourceState.CREATOR` + `AttributionSource(state)` 绕过 uid 校验；`out/inout` 参数必须给方向表，长度对不上直接放弃解码（不能降级全 IN），并校验指针推进；写 reply 前校验运行时类型与声明类型兼容；hook 执行后写 reply 失败不能退回转发（清 Parcel 写异常结束事务）。
- 跨 JNI 能力边界：未认领时转发原始调用方 Parcel，改 args 不影响转发，需 `NativeCalls.call*` 再问真实服务（靠同接口重入闸门，深度 8、ThreadLocal 栈）；ask-real 失败必须抛异常不能返回 null；`IWindowSession` 等按平台签名反射选方向表；按名字找接口方法用 `HookUtils.findMethod`（`getMethod(name)` 是零参陷阱）。
- 通知/PM 等守卫三类：`checkCallerIsSameApp` 换包名、只认 system 的给类型正确的默认值、`enforcePolicyAccess` 空操作；`ParceledListSlice` 必须解包；`NotificationManager` 渠道/分组走 BlackBox 服务端存储、key 是访客包名（`resolveGuestPackage`）；不带 `...WithoutChannels` 的接口必崩。
- 其他关键 bug 教训：`ComponentInfo.applicationInfo` 绝不能 null（组件指向 `PackageInfo.applicationInfo` 同一实例）；`PackageInfo` 的 `getPackagesForUid`/`getNameForUid` 不能共用 hook；`hooks.put` 同名静默覆盖；会改状态的 PM 接口对虚拟包 no-op；`processLock` 只保护索引、禁止锁内 binder/等待/kill/link；`UserHandle.getUserId` 用 `BUserHandle`；`MethodParameterUtils` 有广播 userId 收敛工具。

## 4. Xposed 插件（`plugins/plugin-xposed`）
- 已插件化，宿主完全不知道 Xposed；入口 client `ClientEntry`（`BEFORE_APPLICATION_CREATE` 调 `XposedSupport.install`）+ main `MainEntry`（注册 `XposedUiPage`），无 service 入口。
- 路径 `<virtual>/cache/plugin-data/xposed/`，旧 `cache/xposed/` 自动迁移；`config.json` 单条容错、永不抛；scope 两维（访客包名+进程名），空列表 = all。
- 模块入口只看 `assets/xposed_init`（去 BOM、行尾 `#` 注释、类名校验）。
- LSPlant 唯一 import 点在插件 `XposedHookEngine`；回调 priority 降序、before 抛异常原方法照常执行（不短路）、after 逆序并回滚 result/throwable；`XCallback.Param` 非泛型。
- api82 签名必须精确（`getXposedVersion()` 返回 int、`hookAllMethods` 返回 `Set<Unhook>` 等）；`findMethodBestMatch` 按实参可赋值性选重载，不能报 ambiguous。
- 类加载器：**模块加载器必须是 `dalvik.system.DexClassLoader` 本身不能子类化**；父加载器收紧为 `XposedFrameworkParentLoader`；宿主 APK 类对模块不可见。
- 资源 API 部分实现（`android.content.res.XModuleResources/XResources/...` 精确类名白名单）；`handleInitPackageResources` 可用但 `resparam.res` 恒 null；`AndroidAppHelper` 只实现部分。
- CheckJNI 由插件 `check_jni.c`（xDL 解析 ART `SetCheckJniEnabled(false)`）在 `ClientEntry.onLoad` 最早关闭；模块 APK 去写位（`chmod 0444`，失败拷 `dex/<id>/`）；native 解压跳过条件必须 大小+CRC32 都一致；配置编辑走 `XposedConfigJson` 原地改 + 原子替换（不能用 Parser 重写）；启停只改 `modules[].enabled` 不改文件名；先落 APK 再写 config。

## 5. Native 层
- **全面 C11**（`-std=gnu11` + `_GNU_SOURCE`），每模块一个头，`box_<模块>_*` 自由函数、`box_*_t`、`BOX_*` 宏；禁止 namespace/class/lambda/std::function/`unique_ptr`（jni 树内）；只剩 4 个 C++ 桥接 TU（`lsplt_bridge.cpp` + lsplant 3 个 cpp）。
- CMake 显式列举 10 组 `BOX_*_SOURCES`，**新增 .c 必须改 CMake**。`libvmpreload.so` 全量，`libvmcore.so` = vmcore.c（7 native）+ lsplant 3 cpp，通过 DT_NEEDED 依赖 vmpreload。`bmlink` 还编 `config.c` + `containers.c` 并 `-Wl,-Bsymbolic`。
- PCH：`_GNU_SOURCE` 必须写在 `target_compile_definitions`；PCH 不放项目头；Dobby 不加 PCH。
- preload 模块：`link`(0)/`hide`(100)/`io`(200)/`syscall`(300)；**crc(400) 未注册**（代码编入但默认不初始化）；唯一 env 是 `BOX_VPID`；唯一的“开关”是 env 门 `box_preload_is_enabled()`；无运行期能力开关。
- **hook 后端**：`BOX_HOOK_INLINE_FRAMEWORK` / `BOX_HOOK_PLT_FRAMEWORK` 必须是 `#define` 宏（用 enum 会让 `#if` 恒 0）；当前 `DOBBY + BYTEHOOK`，**PLT 优先、inline 兜底**；ShadowHook 固定 MULTI、ByteHook MANUAL；`LSPLT 当前不可用`（启动 SIGSEGV）；`g_entries` 哈希记录入口状态；`box_hook_install` 返回 `box_hook_inline_outcome_t`（不要退回 bool）；`box_hook_slot_t` 是 `_Atomic(void*)` 结构；io 表 ~100 符号全部无 `force_inline`（恢复会改 libc 代码页）。
- **xDL**：所有 `dlopen/dlsym/dl_iterate_phdr` 只能走 `common/xdl-bridge.h` 的 `box_xdl_*`；`xdl_iterate_phdr` 跳过主可执行映像、默认 basename（需 `XDL_FULL_PATHNAME`）、`dli_fbase` 是 load bias；`xdl_addr` 缓存链表无锁需自锁（静态互斥量、不用 pthread_once，fork 安全）；插件要用 xDL 必须编进自身 so。
- **io 路径重定向**：唯一头 `io/io.h`，100 个 slot 定义在 `io_state.c`；`redirect_map.c` 与 `PathRedirect.java` 一一对应，改一边必须同步另一边；三入口 `apply_redirect_into/buf/string`（string 版禁止 vfork）；已在虚拟根直接短路；`PathArena` 16 槽 TLS；兜底一律裸 syscall `sys_*`；`/data/app/~~*/oat` 放行**已回退**（`is_real_oat_path` 删除），`base.apk` 放行保留；execve 单飞 + `.bss` 缓冲 + 只下发 `BOX_VPID`；失败轨迹 `exec_trace.log`。
- **hide**：能力无条件（无策略开关）：`map_hider`（read 行过滤、fail-open、锁序铁律、`verify_map_view` 自检）、`phdr_hider`（地址区间判自身、`dl_iterate_phdr` 伪装）、`fake_prop`（三个取值入口）、`fake_build`。已永久删除 merge/memory_hider/cross-process 等，不要恢复。
- **fake_prop 关键**：只读无锁 seqlock；hook 体内不 LOG；`copy_value` 必须严格复刻 bionic（`strnlen`+`memcpy`+单 NUL），**不能 `strncpy` 补满**（否则写穿调用方栈 → `stack corruption`）；不自造 prop_info。
- **syscall**：只插桩应用 SO 的 `svc` 站点且只对有消费者的号（默认 `BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK=0`）；读内存只用 raw `process_vm_readv`；四道校验 + `PatchGuard`；就绪判据 `is_library_linked`；扫描 fail-closed；观察者 16 个、位图 512；框架目录排除（`/virtual/cache|system`, `files/.shim/`）。
- **crc**：当前未注册；策略“磁盘侧为主”（镜像文件 = 活内存，fd/路径身份修正，raw svc 桥，兜底内存改写）；不保留常开 fd；镜像重建 250ms 节流；三缓冲+读者计数快照表；加载时同步插桩（`register_library_load_observer`）；`on_library_loaded` 不能挪后台。
- **link**：AF_UNIX `SOCK_SEQPACKET` 抽象命名空间 `\0blackbox.link.<uid>` + 每端 256KB SPSC 共享内存环（`SCM_RIGHTS`），无 binder；协议 v4；service 侧 `link_service.*`/`link_ancestry.*` 只在 `Bcore/src/main/jni/link/` 编进 `bmlink`，与 vmpreload 共用 `link_registry/link_socket/link_shm`；**禁止在读线程发同步请求**（客户端读线程必须先起）；锁序 `mutex → region_mutex`，回调 Java 必须在锁外；`Connection` 引用计数；fork 后重建全部客户端状态（`pthread_atfork` 或按 pid 惰性校验，绝不 lock 旧状态锁）；`hooked_execve` 注入判定必须包含“本进程是虚拟进程”。
- **binder native**：只编进 `vmcore`（`binder_java.c` include jni.h）；符号 `_ZN7android14IPCThreadState8transactEijRKNS_6ParcelEPS1_j`；必须 `force_inline`；事务头纯字节解析（绝不能用会推进 `mDataPos` 的 Parcel reader）；空 Parcel 直通；`Parcel.obtain(long nativePtr)` 复用真实 Parcel（不能 unmarshall）；同接口 `_Thread_local` 重入闸门深度 8；槽未就位 forward 返回 `UNKNOWN_TRANSACTION`；新增被拦截接口只在 `NativeBinderInterceptors` 加一行 register。
- **§5.7 关键修复（不要改回）**：Dobby/ShadowHook 页权限恢复；`svc` 全量插桩→按消费者；Dobby arm64 LDR 7 变体与 PRFM 重定位修复；`ComponentInfo.applicationInfo` 非 null；`processLock` 锁外慢调用；`fake_prop` `strncpy` 栈溢出→`strnlen+memcpy`；fdsan 属主 tag（`sys_close` 走 `android_fdsan_close_with_tag`（弱符号，API<29 回落裸 syscall）、`open` 后清 tag、新增 `sys_dup2`、`hooked_close` 先 forget）；exec env 追加逐条检查 511 容量；路径映射保存/恢复 errno；`hook.h` enum→`#define`；**SIGBUS 根因 = `libanogs.so` 裸 `rt_sigaction` 装垃圾 handler**，由 `preload.c` 构造器装 seccomp/SIGSYS guard 拦截（只拦 libc/linker64 之外的 raw rt_sigaction，模拟成功；过滤标准信号 1..31，放行实时信号）；loader watch 改为替换 linker `__loader_dlopen` / `__loader_android_dlopen_ext`（同步通知 + 后台扫描，不再用返回点 DobbyInstrument）；oat 放行导致 cookie[0] 变 `OatFile*` 崩 → 已回退；Xposed `UnHook` debug JNI id 崩溃 → `lsplant-unhook-guard`；socket 断开 ≠ 进程退出（`onLinkClientGone` 看 `/proc/<pid>/stat` 状态位，活着保留，`createChildProcess` 复用同 pid 记录）；preload 构造早于 C++ 静态构造（lsplt 的 mutex/list/map 改函数内静态、页大小按需取）。
- **整体结论**：SIGBUS 根因已修；游戏仍会因 Tencent ACE 反虚拟化自退（真实安装包正常），可能超出 BlackBox userland 范围，需产品层面规避或测无 ACE 应用验证本体。

## 6. 环境 / 其他
- 设备安卓16/API36/arm64；网络 `web_fetch` 常受限但 `curl` 可访问 android.googlesource.com；`.tmp/` 有 AOSP 摘录与参考资料（`status.md` 属另一个项目不要读）；`Bcore/bin/` 是噪音旧副本；根 `.gitignore` 首行残留 `@@ -0,0 +1,84 @@` 不用修。
- `docs/struct/` 44 篇 + `docs/link.md` + `docs/new-struct.md`；`docs/doc/` 早期 8 篇。
- 无害噪音日志：bad env 注入、non-JNI local ref、ashmem pin、CursorWindow、avc denied、厂商适配 ClassNotFound、JSON 容错、io preload 输出等。
- 待办/未闭环：release R8 回归、io 100 hook 真机回归、mprotect hook 地址 0 问题、crc 对抗、ACE 反虚拟化、旧版 `libanort` LRT fault 等。

## 7. 2026-12 native 全面升级（0.10.20 后续未提交改动）
- 代码注释已按要求压到约 1%（只留极少数不变量）；不要把这些大段说明加回来。
- io：`redirect_map.c` 与 `PathRedirect.java` 已同步修复 `..` 路径逃逸；映射前/短路判据都拒绝带 `..` 段；新增 `box_util_path_has_parent_segment`。**虚拟根防重入必须保留 `strstr` marker 检查与配置前缀 `contains` 检查**（0.10.21 曾删掉 marker 检查，导致虚拟应用内路径被反复前置 `files/virtual`，MT 管理器内所有目录看起来变成文件/ENOENT）；改映射必须继续两边同步。
- io（0.10.22 后补充）：对已存在的重复虚拟根路径（如 `files/virtual/files/virtual/...`）做**折叠后重新映射**，可修复 MT 管理器等已持久化的坏路径；宿主自身的外置目录 `/storage/emulated/<uid>/Android/{data,obb,media}/<host>` 及其 `/sdcard` 别名**不映射**，避免把宿主 external files（虚拟根父目录）映射进虚拟树。
- hook：`hook_backend.c` 移除了 `INLINE_NONE` 时对 PLT-only 的提前拒绝；ShadowHook 页权限捕获不完整直接失败。**pt2 对 `backend-lsplt.c` 的重写导致 PLT hook 整体失效（0.10.22 后已恢复为 pt1 实现）——不要直接启用那份 ELF 范围/UNDEF-only 重写，除非重新在真机验证 PLT 安装成功。**
- link：客户端校验 `SO_PEERCRED` uid；SCM_RIGHTS 多余 fd 全关；连接 fd 由读线程独占关闭；shm 校验 fstat 大小；同连接读线程禁止同步请求（`_Thread_local` 闸门）；fork 子进程补 `report_as_child`。
- crc：svc gate/observer 路径先用 `box_syscall_read_self_memory` 安全读取；stub patch 加互斥；镜像填充/校验不直接解引用可能已 unmap 的源内存；memfd 加 CLOEXEC；svcbridge 不再重复注册 openat observer。
- exec/binder：zip shim 强制 STORED 且校验 local header；包名白名单校验；exec trace 每次 open/write/close；binder dispatch 拒绝超过 INT32_MAX 的 code/argsOffset。
- lsplt/lsplant：pt2 对 `lsplt/`（`elf_util`/`lsplt.cc`）的收紧同样已随 PLT 修复回退到 pt1 版本；lsplant xz 解压上限等其余改动保留。
- 静态验证：68 个 native 源文件已用 NDK clang `-fsyntax-only` 全过；仍需开发者真机编译回归。

---

说明：DSH 的上下文压缩功能是聊天界面的 `/compact` 命令（人工触发，agent 无法自行调用）。上面是我对记忆文件内容的压缩；如果你要的是把整个会话历史替换为摘要，请在输入框执行 `/compact`。

## 8. 2026-12 box-client 清理（结构/注释收敛）
- `BClient` 已拆为「身份/配置静态访问 + IBClient AIDL 端点 + 进程状态门面」约 300 行；应用绑定逻辑移入 `client/app/`：`GuestApplication`（bind 主流程 + 状态）、`GuestApk`（split/资源/network-security-config/诊断日志）、`ProviderInstaller`（provider 安装与延迟重试）、`ServiceFactory`（createService/createJobService 去重）、`GuestReceivers`（静态 receiver 注册 + scheduleReceiver 投递）。
- `BClient.mainThread()` 结果已缓存；`LoadedApk.getClassLoader` 在 bind 阶段只解析一次并缓存在 `GuestApplication`（`getClassLoader()` 按需兜底重试），服务创建复用该缓存。`BClient.handleBindApplication`、`registerReceivers`、`getParentVpid`、`HANDLE_*` 常量、`CrashHandler`、嵌套 `AppBindData` 已删除；`BClient.getClientConfig` 依赖 volatile 字段，不再 synchronized。
- 目录调整：`DebugInputBridge` → `client.debug`；共享 hook 小工具（`ConstantHook`/`ReplaceCallingPkgHook`/`ReplaceFirstPkgHook`/`ReplaceLastPkgHook`/`ReplacePkgHook`）从 `hook.proxies` 移到 `hook`，`PermissionCacheCompat` → `hook`；`record/service/ServiceRecord` → `stub/record`；`hook.proxies.global` 删除（`AntiDetectHelper`+`ClassLoaderStub` 合并为 `hook/provider/ProviderClassFilter`，`VirtualIdentity` 删除、IMSI 直接读 `DeviceConfig`）；`DeviceConfig.androidId` 字段删除。
- 注释：client 全量从约 6350 行压到约 730 行（~3.7%），只留 1 行不变量；`printStackTrace` 92→0；manager 层统一走 `BlackManager` 的 `call/run/callRetry/runRetry`（业务异常兜底返回 fallback，不再 NPE）；`NativeBinderInterceptors` 改方法引用登记；删除 `NativeBinderInterceptor.dumpStats/registeredInterfaceCount`、`NativeBinderRegistry.Interface.getDescriptor`、`ClientSystemEnv.suPackages`、`ServiceConnectionStubX.Connection.guestBinder`（`VMCore.native_binderStats` 暂无 Java 调用方）。新代码不要把这些注释/回退逻辑加回来。
- 静态验证：box-client 全量用 `javac`（android-36 + 已构建模块 classes.jar）通过；跨模块引用（Bcore/IronCore、box-server 引用 client 的 8 个文件）同样编译通过。仍需开发者真机回归。

## 9. 2026-12 crc/hide 全面升级（未提交）
- hide/*maps 行过滤器语义**必须配合清空 line->size**：`link_hidden.c` 之前只返回 true 不清空，导致隐藏 so 实际没从 maps 消失；已修复。新增 `hide/classhide.c` 的 `box_hide_classhide_path()`，在 map_hider 内与 link 滤镜叠加：隐藏 owned 目录、`.art_cache_`/`.artwork`、以及 host 包 `/data/app/<host>-*/` 全部映射和 host 用户目录下 `apk/dex/vdex/odex/art/oat`；host 包名由 `box_config_set_host_package()` 保存（link_client 应用 remote config 时写入）。phdr_hider 的 `needs_disguise` 也接 classhide。
- hide：map_hider read chunk 16KB，maps 流在非 0 偏移时复用已缓存 kind（避免每次 read 都 readlinkat），classhide/链接滤镜共用；phdr_hider 收集 framework 模块地址区间表（不再只认 libvmpreload 自身，vmcore/lsplant 回调也直通）；fake_prop 加 name_hash 先过滤。
- crc：磁盘镜像去掉 4096 slack（文件大小=模块大小，读到头不再多 4KB 零，视图大小自洽）；镜像容器子目录与文件名加入每进程随机 token（`.art_<token>` / `.art_cache_<pid>_<token>_<idx>.bin`），views/dirent 过滤对应隐藏，路径猜测失效；目标模块扩到 libc/libart/libm/libdl/liblog/libandroid_runtime/libnativehelper/libbinder/libutils/libbase/libcutils；memread 偏移回推前先用 fd 状态缓存跳过非 self-mem fd（不再每次 read 发 lseek）。
- crc svcbridge 隐藏性：新增 raw svc 观察者与 gate 分支覆盖 readlinkat（/proc/self/fd 归还真实模块路径）、faccessat/faccessat2、open（若平台有 __NR_open）、newfstatat/statx 的镜像路径与 /proc/self/fd 路径修正；gate 的 readlinkat/faccessat/open/newfstatat/statx path 分支补齐；watchdog 轮询改为指数退避（10ms→2s，探查/扫页间隔分离）降低空转。
- 静态验证：本次修改的 12 个 native 文件用 NDK clang `-fsyntax-only -Wall -Wextra` 通过；仍需开发者真机编译回归（特别关注 crc 随机镜像名与 classhide 对 host apk maps 的隐藏是否影响 ART）。

## 10. 2026-12 crcbypass 对抗 GOT/libc 完整性检测加固
- 检测样本（native_lib.cpp）会：用匿名页 svc 跳板 raw openat2 读 libc、raw newfstatat(AT_EMPTY_PATH) 校验 fd/path inode、直接解引用 libc 内存做 CRC32、解析 libc JUMP_SLOT/GLOB_DAT 检查 GOT 目标（匿名可执行/非系统模块即报错）、dlsym/loader/map_files 交叉验证。
- 关键修复：`hook/backend-lsplt.c` 的 `map_entry_is_target` 跳过 `libc.so`（`backend-bytehook.c` 也 `bytehook_add_ignore("libc.so")`）。否则 LSPLT 会把 libc 自己的 GOT 槽改到 libvmpreload（非系统路径），检测直接报 GOT/PLT 指向非系统模块。libc 代码的 force_inline hook（dl_iterate_phdr）仍由 crc 镜像覆盖。
- 新增 `box_hook_install_generation()`（hook.h/hook_backend.c），每次安装 hook 递增；`crc_snapshot.c` 镜像节流同时比较 hook generation，有新 hook 安装就绕过 250ms 节流重填，避免检测读到旧镜像而报 libc 已修改。刷新时先记 generation 再填，填完写入 slot。
- 已验证语法：hook_backend/lsplt/crc_snapshot 等 NDK clang `-fsyntax-only` 通过（bytehook 头路径未单独编）。

## 11. 2026-12 crcbypass GOT 检测修复（修正上一轮）
- 上一轮在 `backend-lsplt.c` 跳过 libc.so 导致真机 PLT hook 全部失效（已回退，`backend-bytehook.c` 的 libc ignore 也回退）；不要在 LSPLT/ByteHook 目标发现层排除 libc。
- 新方案：保留 libc GOT/PLT hook 原样，新增 `crc/crc_bypass.c` 的 `box_crc_install_dynamic_hide()`（crc_init 在镜像填充/安装前调用）：通过 box_xdl_iterate 定位 libc 的 PT_DYNAMIC，mprotect 该页后可写，把内存中 `.dynamic` 的 `DT_PLTRELSZ`/`DT_RELASZ`/`DT_RELRSZ` 改为 0，再恢复原页权限。检测用内存 `.dynamic` 遍历 JUMP_SLOT/GLOB_DAT 时找不到重定位表，GOT/PLT 检查自然为空；libc 的 GOT 仍指向 hook replacement，PLT hook 全部正常。`.dynamic` 位于 RELRO（可写 PT_LOAD 的只读映射），crc 镜像复制活内存且该段不被段级 CRC 判篡改，所以内存/磁盘仍一致。
- 已用 NDK clang `-fsyntax-only -Wall -Wextra` 检查 `crc_bypass.c`/`crc_init.c`/`hook_backend.c`/`backend-lsplt.c`/`crc_snapshot.c` 通过；待真机回归。

## 12. 2026-12 android-mirror 精简
- 新增 `scripts/prune_android_mirror.py`：扫描 box-client/share/server 的导入、简单名（按 Java 导入优先级解析）、全限定名与反射字符串，求 android-mirror 传递闭包；默认 dry-run，`--apply` 删除未引用源文件，`--report` 输出 JSON 报告。
- android-mirror 源码由 288 个（261 java + 27 aidl）精简为 100 个（89 java + 11 aidl），删除 188 个未引用文件；`aidlPackagedList` 中的 `IServiceConnection` / `IAccountManagerResponse` 因构建配置引用被保留。
