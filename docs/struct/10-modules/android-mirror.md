# :Bcore:android-mirror — 隐藏 API 反射镜像

> 最底层的 `com.android.library` 模块，`namespace xin.micro.android_mirror`，289 个源文件。
> 它把 Android 框架的 `@hide` 类 / 内部类 / 私有字段 / 私有方法「镜像」成编译期可见的 Java 类，
> 供框架用反射以类型安全的方式访问隐藏 API。**它是依赖树的叶子，没有任何项目内依赖。**

配置来源：[`../../../Bcore/android-mirror/build.gradle`](../../../Bcore/android-mirror/build.gradle)。

---

## 职责 / 定位

- 提供 `android.*` / `com.android.internal.*` / `dalvik.system.*` / `libcore.io.*` 等隐藏类与
  内部类的「镜像」Java 类（**Java 包名是 `mirror.android.app.*` 而非 `android.app.*`**，例如
  `mirror.android.app.ActivityThread`），字段名 / 方法签名与 AOSP 对齐，框架代码用
  `mirror.RefClass` / `RefObject` / `RefMethod` 风格的反射访问它们。
- 代表类（文件路径按 AOSP 包名铺在 `src/main/java/android/...` 下）：
  `Bcore/android-mirror/src/main/java/android/util/Singleton.java`
  （`mirror.android.util.Singleton`，`RefClass.load(Singleton.class, "android.util.Singleton")`）、
  `Bcore/android-mirror/src/main/java/android/app/ActivityManagerOreo.java`
  （含 `IActivityManagerSingleton`）、
  `Bcore/android-mirror/src/main/java/android/app/IActivityManager.java` 等。
- **配合** `HiddenApiBypass.addHiddenApiExemptions("")` 使用：该调用在
  `Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java:149` 的
  `doAttachBaseContext()` 里（SDK ≥ P），解除 ART 的隐藏 API 访问限制；
  `android-mirror` 本身只提供「编译期可见」的镜像，不负责解除限制。

### 为什么需要它

1. **绕过隐藏 API 限制**：Android P 起 ART 对 `@hide` API 做反射/调用拦截，框架又必须读写
   `ActivityThread`、`ActivityManager`、`Singleton` 等内部状态才能 Hook 系统服务。
   `HiddenApiBypass` 负责解除运行时限制，`android-mirror` 负责让代码「看得见」这些符号。
2. **集中管理反射**：把上百个隐藏类/字段/方法签名集中在一个模块里，避免各 Hook 类里散落
   `Class.forName("...")` 与字符串签名；AOSP 版本差异（如 Oreo 分支）也在这里集中适配
   （`ActivityManagerOreo` 即是版本分支的例子）。
3. **编译期可见、运行期反射**：镜像类在编译期提供类型与签名，运行期通过反射定位真实类，
   既便于 IDE / 静态检查，又不会把 framework 内部类打进 APK。

### build.gradle 关键开关

| 配置项 | 值 | 说明 |
|---|---|---|
| `namespace` | `xin.micro.android_mirror` | — |
| `aidl` | `true` | 模块内带系统 AIDL 的镜像声明 |
| `aidlPackagedList` | `["android/app/IServiceConnection.aidl", "android/accounts/IAccountManagerResponse.aidl"]` | AGP 9 DSL：`aidlPackageWhiteList(String...)` 已移除，改用 `aidlPackagedList` 属性，只把这两个 AIDL 打包发布 |
| 依赖 | `androidx.appcompat:appcompat:1.7.0` | **无 `project()` 依赖，最底层** |

> 源码 `Bcore/android-mirror/src/main/aidl/` 下还有 27 个系统 AIDL 镜像
> （`IAccountAuthenticator`、`IActivityManager/ContentProviderHolder`、`IJobService`、
> `IPackageInstallerSession`、`ILockSettings` 等），但只有上表两个进 `aidlPackagedList`。

### 被谁依赖

```
:Bcore              -> :Bcore:android-mirror
:Bcore:box-share    -> :Bcore:android-mirror   （唯一项目内依赖）
:Bcore:box-client   -> :Bcore:android-mirror
:app                -> :Bcore / :box-share / :box-client（间接）
```

---

## 关键内容

### 源码规模与包结构（根目录 `Bcore/android-mirror/src/main/java/`）

`src/main/` 共 289 个文件（其中 `.java` 261 个）；镜像按 AOSP 包名铺开，主要包：

| 子包 | 镜像内容（示例） |
|---|---|
| `android/app/` | `IActivityManager`、`ActivityManagerOreo`（`IActivityManagerSingleton`）、`ActivityThread`、`ActivityTaskManager`、`LoadedApk`、`ActivityManagerNative` 等 |
| `android/app/admin/`、`backup/`、`job/`、`role/`、`servertransaction/`、`usage/` | 各系统服务内部接口镜像 |
| `android/content/`、`content/pm/`、`content/res/` | `Intent`、`PackageParser`、`ComponentInfo`、`ParceledListSlice` 等 |
| `android/os/` | `Build`、`ServiceManager`、`UserHandle`、`Process`、`Bundle` 兼容等 |
| `android/util/` | `Singleton<T>`（隐藏的单例基类） |
| `android/location/`、`media/`、`net/`、`nfc/`、`telephony/`、`view/`、`widget/` | 各 Manager / 内部 Stub 镜像 |
| `android-fake/app/`、`content/`、`location/`、`os/` | 厂商 / 兼容分支的「伪」镜像 |
| `com/android/internal/*`（`app/`、`os/`、`policy/`、`telephony/`、`view/` 等） | `com.android.internal` 内部类镜像 |
| `dalvik/system/`、`java/lang/`、`libcore/io/`、`oem/` | 运行时 / 底层 / OEM 隐藏类镜像 |

> `android-mirror` 的类几乎都是「字段名 = 真实成员名」的空壳 + 静态反射描述符，
> 不实现业务逻辑。真正干活的是 `box-client/.../hook/` 下的 Hook 类，它们引用这些镜像。

---

## 硬约束 / 陷阱

- `aidlPackagedList` 是 AGP 9 的属性，拼错或沿用旧的 `aidlPackageWhiteList` 会配置失败；
  新增需要随 AAR 发布的 AIDL 必须同步这个列表。
- 镜像类签名必须与被运行设备 AOSP 版本一致；版本分支（如 `ActivityManagerOreo`）要按
  `Build.VERSION.SDK_INT` 选择，不能写死。
- 本模块没有项目内依赖，不要在这里反向引用 `box-share` / `box-client` / `Bcore` 的类。

---

## 延伸阅读

- Hook 框架（镜像的使用方）：[20-java/03-hook-framework.md](../20-java/03-hook-framework.md)
- 框架入口与 `HiddenApiBypass`：[20-java/01-core-entry.md](../20-java/01-core-entry.md)、[Bcore.md](./Bcore.md)
- 共享层反射工具 `Reflector`：[box-share.md](./box-share.md)
- 知识库：[`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §3
