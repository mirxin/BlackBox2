# box-xposed

给 BlackBox 框架加 Xposed 模块支持。

- 被 `:Bcore:box-client` 依赖（`implementation`），唯一调用点是
  `BClient.handleBindApplication`。
- 启动时读 `<virtual>/cache/xposed/config.json`，按「访客包名 + 访客进程名」过滤作用域，
  再加载 `<virtual>/cache/xposed/<id>.apk`。
- 模块侧 API 是 `de.robv.android.xposed.*`，签名与官方 Xposed 一致，见文末对照表。

---

## 1. 目录布局

```
<virtual>/cache/xposed/           ← XposedPaths.root()，整个宿主共享一份
├── config.json                   启动时读取的配置
├── qqpatch.apk                   模块归档（就是普通的 Xposed 模块 APK）
├── lib/<id>/                     从 APK 解出来的 lib/arm64-v8a/*.so
├── odex/<id>/                    DexClassLoader 的 dex 输出目录
├── dex/<id>/                     APK 副本（仅当 APK 无法就地 chmod 时出现）
└── prefs/                        XSharedPreferences 优先读取的目录
```

`<virtual>` 是虚拟树根（`BEnvironmentX.getVirtualRoot()`），实际位置是
`/data/data/xin.micro.blackboxa64/virtual`。

仓库里带了一份可直接改的样例：[config.example.json](config.example.json)。
推到设备上：

```bash
adb push config.example.json /data/local/tmp/config.json
adb shell "run-as xin.micro.blackboxa64 mkdir -p files/virtual/cache/xposed"
adb shell "cat /data/local/tmp/config.json | run-as xin.micro.blackboxa64 tee files/virtual/cache/xposed/config.json"
```

（模块 APK 同样 `adb push` + `run-as ... cp` 到 `files/virtual/cache/xposed/xxx.apk`。）

---

## 2. config.json

```json
{
  "apiVersion": 1,
  "enabled": true,
  "modules": [
    {
      "id": "qqpatch",
      "apk": "qqpatch.apk",
      "enabled": true,
      "scope": {
        "packages": ["com.tencent.mobileqq", "com.tencent.tim"],
        "processes": ["*"]
      }
    },
    {
      "id": "globalthing",
      "apk": "globalthing-1.4.apk",
      "scope": "all"
    }
  ]
}
```

| 字段 | 必填 | 默认 | 说明 |
|---|---|---|---|
| `apiVersion` | 否 | `1` | 目前只接受 `1`，其它值整份配置作废 |
| `enabled` | 否 | `true` | 总开关，`false` 时一个模块都不加载 |
| `modules[]` | 是 | — | 模块条目数组，缺失时等于没配 |
| `modules[].id` | 是 | — | `[A-Za-z][A-Za-z0-9_.-]*`，同时是日志前缀与解压目录名 |
| `modules[].apk` | 否 | `<id>.apk` | 相对 `cache/xposed/` 的文件名，只允许同目录 `.apk` |
| `modules[].enabled` | 否 | `true` | 单模块开关，与 scope 是「与」关系 |
| `modules[].scope` | 否 | `all` | 见下节 |

**解析是单条容错的**：某个条目写坏（缺 id / id 非法 / apk 名不合法）只跳过这一条并打日志，
其余照常生效；只有整份 JSON 语法错误或 `apiVersion` 不支持时才整体停用。
配置文件不存在 = 不加载任何模块，不会报错也不会阻塞启动。

### 2.1 scope

三种写法等价于「所有包、所有进程」：

```json
"scope": "all"
"scope": { "all": true }
(省略 scope)
```

按两维约束：

```json
"scope": { "packages": ["cn.kuwo.player"], "processes": [":remote"] }
```

匹配规则：

1. `packages` 非空 → 访客包名必须命中其中一项；空 → 任意包名；
2. `processes` 非空 → 访客进程名必须命中其中一项；空 → 任意进程；
3. 每一项支持 `com.example.app`（精确）、`com.example.*`（前缀）、`*`（任意）；
4. `processes` 还允许只写冒号后的段：`:remote` 或 `remote` 都能命中 `pkg:remote`。

> 为什么有进程维度：框架里一个访客应用会起多个进程（QQ 的 `:MSF`、`:qzone` 等），
> 很多模块只应该进主进程，进了子进程反而会因为重复初始化出问题。

---

## 3. 模块 APK 的要求

1. `assets/xposed_init`：一行一个入口类名，`#` 开头是注释。**这是唯一的入口声明方式**
   （与 Xposed 规范一致），不需要 AndroidManifest 里的 meta-data。
2. 入口类实现下面任意组合的接口：
   - `IXposedHookZygoteInit` —— 每进程调用一次，在 `handleLoadPackage` 之前；
   - `IXposedHookLoadPackage` —— 作用域命中时调用，携带包名/进程名/ClassLoader；
   - `IXposedHookInitPackageResources` —— **只做编译兼容，不会被调用**（无资源替换）。
3. `lib/arm64-v8a/*.so` 会被解到 `cache/xposed/lib/<id>/` 并 chmod 成只读+可执行，
   模块里 `System.loadLibrary("xxx")` 直接可用（`DexClassLoader` 的 nativeLibraryDir 指向这里）。
4. 类加载器是 [`XposedModuleClassLoader`](src/main/java/xin/micro/blackbox/xposed/loader/XposedModuleClassLoader.java)，
   **不是**普通 `DexClassLoader`：
   - `de.robv.android.xposed.*` / `java.*` / `android.*` 等**父优先** —— 模块自带一份
     `XposedBridge` 也不会生效，不会出现「两份 XposedBridge 各自记 hook 状态」；
   - 其余类**子优先** —— 模块打包的 kotlin / okhttp 等依赖从自己的 dex 取，
     不会被宿主 APK 里同名但混淆结果不同的类遮蔽（见下）。

最小模块（**按官方 api82 写法即可，不需要改代码**）：

```java
// 文件：assets/xposed_init（一行一个入口类名）
// com.example.mymod.Entry
package com.example.mymod;

import de.robv.android.xposed.*;
import de.robv.android.xposed.callbacks.XC_LoadPackage;

public class Entry implements IXposedHookLoadPackage {
    @Override
    public void handleLoadPackage(XC_LoadPackage.LoadPackageParam lpparam) throws Throwable {
        if (!lpparam.packageName.equals("cn.kuwo.player")) {
            return;
        }
        // lpparam.classLoader 是访客 APK 的加载器，找访客类必须用它
        XposedHelpers.findAndHookMethod(
                "cn.kuwo.player.MainActivity", lpparam.classLoader,
                "checkLicense", XC_MethodReplacement.returnTrue());
    }
}
```

### api82 兼容性（重要）

模块是按官方 api82 的 jar 编译的，**所有调用点都在链接期绑定到具体签名**。返回类型或参数
类型对不上就会 `NoSuchMethodError` —— 现象是「模块装了但完全不生效」。本框架实现的签名
全部对齐 api82：

| api82 成员 | 签名 |
|---|---|
| `XposedBridge.XPOSED_BRIDGE_VERSION` | `public static final int` = **82** |
| `XposedBridge.getXposedVersion()` | 返回 **`int`**（不是 String） |
| `XposedBridge.hookMethod` | `Unhook hookMethod(Member, XC_MethodHook)` |
| `XposedBridge.hookAllMethods` | 返回 **`Set<Unhook>`**（不是 int） |
| `XposedBridge.hookAllConstructors` | 返回 **`Set<Unhook>`** |
| `XposedBridge.invokeOriginalMethod` | `(Member, Object, Object[])`，语义不完整，已 `@Deprecated` |
| `XposedBridge.deoptimizeMethod/Constructor` | 存在但是空实现（只记日志） |
| `XposedHelpers.findAndHookMethod` | `(Class, String, Object...)` 与 `(String, ClassLoader, String, Object...)` |
| `XposedHelpers.findAndHookConstructor` | `(Class, Object...)` 与 `(String, ClassLoader, Object...)` |
| `XCallback` / `XCallback.Param` | 存在；`param.getExtra()` 恒 null |
| `IXUnhook<T>` | **带类型参数的接口**，有 `getCallback()` |
| `XC_MethodHook` | `extends XCallback`；含 `MethodHookParam`、`Unhook` |

`parameterTypesAndCallback` 的约定：**参数类型在前、回调在最后**，最后一项必须是
`XC_MethodHook`。本框架按这个约定拆解。

> 框架自己的标识用 `XposedBridge.getFrameworkName()`（非 api82 成员），
> 不要用 `getXposedVersion()` 做字符串判断 —— 它按 api82 返回 int。

hook 一个方法：

```java
XposedBridge.hookMethod(
        XposedHelpers.findMethodExact(clazz, "checkLicense"),
        XC_MethodReplacement.returnTrue());

// 或者
XposedBridge.hookAllMethods(clazz, "isVip", new XC_MethodHook() {
    @Override
    protected void beforeHookedMethod(MethodHookParam param) {
        param.setResult(Boolean.TRUE);
    }
    @Override
    protected void afterHookedMethod(MethodHookParam param) {
        // 也能在这里改写最终返回值
    }
});
```

构造方法用 `XposedBridge.hookAllConstructors(clazz, callback)` 或
`hookMethod(clazz.getDeclaredConstructor(...), callback)`；`param.thisObject` 为 null，
`param.args` 是构造参数。

---

## 4. 实现要点 / 与真实 Xposed 的差异

| 项目 | 真实 Xposed | 本框架 |
|---|---|---|
| 工作位置 | zygote | 访客进程内（`handleBindApplication`，`makeApplication` 之前） |
| `handleLoadPackage` 次数 | 每包一次 | **每进程一次**（一个应用 N 个进程 = N 次） |
| `initZygote` | 全局一次 | **每进程一次**，`startsSystemServer` 恒 false |
| 资源替换 | 支持 | 不支持，`IXposedHookInitPackageResources` 不回调 |
| 隐藏模块（`isModuleActive` 等） | 需要 | 不需要：模块与宿主同 uid，直接可见 |
| 读取模块 SharedPreferences | 靠 root/shell 通道 | `XSharedPreferences` 直接按文件路径读 |
| hook 后端 | 自研 art 层 | LSPlant（`Bcore/lib-lsplant`） |
| 回调抛异常 | 影响目标方法 | **吞掉并记日志**，before 阶段出错按默认返回值短路 |

### 4.1 为什么 hook 只在一处安装

`XposedHookEngine` 是全项目**唯一**直接 import `xin.micro.blackbox.lsplant.*` 的地方。
`DEVELOPER.md` 规定「lsplant 只给插件用」，Xposed 支持是经确认的例外；把它收敛到
一个类里，以后换 hook 后端（例如换成自研 art 层）只需要改这一个文件。

LSPlant 对一个 `Member` 只能 hook 一次，所以多个模块 hook 同一个方法时由引擎维护
「目标 → 回调链」，第一次 hook 时装 LSPlant，之后只往链上加；链空了才真正 unhook。
回调按 `priority` 降序执行（`PRIORITY_HIGHEST = 10000` 最先），同 priority 按注册顺序。

### 4.2 为什么挂在 `handleBindApplication`

- 必须早于 `LoadedApk.makeApplication`：模块常在 `handleLoadPackage` 里直接 hook
  访客的 `Application`/首个 Activity；晚一步就会错过 `attachBaseContext`，表现为
  「模块日志有了、hook 不生效」。
- 必须晚于 `VMCore.load()`：LSPlant 在 `libvmcore.so` 的 `JNI_OnLoad` 里初始化。
  `ClientMain.init` 与 `BClient.initProcess` 都已经调过 `VMCore.load()`，`bindApplication`
  时它必然已就绪。
- 老版本 VirtualApp 把装载点放在 `AppInstrumentation.newApplication` 里，那段代码
  已删除并加了注释说明原因（会在每个 classloader 首次创建时重复触发）。

---

## 5. 排错

日志 tag 统一是 `BlackBoxXposed`，按阶段打了固定前缀：

```
adb logcat -s BlackBoxXposed
```

| 前缀 | 阶段 |
|---|---|
| `[config]` | 读 config.json（解析失败的具体位置、被跳过的条目） |
| `[scope]` | 作用域匹配（每个模块命中/跳过及原因） |
| `[inspect]` | APK 检查（入口、native、dex、api 版本） |
| `[loader]` | DexClassLoader 与入口实例化 |
| `[hook]` | 方法 hook 安装（本次新增目标数） |
| `[call]` | 回调执行 |

**排查顺序就是日志顺序。** 一条正常的成功日志长这样：

```
I/BlackBoxXposed: [config] 已读取 …/config.json：启用=true，有效模块 1 个
I/BlackBoxXposed: [scope] 进程 cn.kuwo.player/cn.kuwo.player：配置里共 1 个模块，命中 1 个
I/BlackBoxXposed: [qqpatch][loader] 开始加载 …/qqpatch.apk (52431 bytes)
I/BlackBoxXposed: [qqpatch][loader] assets/xposed_init 声明了 1 个入口 [com.x.Entry]
I/BlackBoxXposed: [qqpatch][loader] DexClassLoader 就绪 odex=…
I/BlackBoxXposed: [qqpatch][hook] 本次新增 hook 目标 3 个，进程内累计 3 个
I/BlackBoxXposed: [qqpatch][loader] 加载完成 qqpatch.apk（scope: …）
```

常见故障与对应日志：

| 日志 | 含义 / 处理 |
|---|---|
| `[config] 配置文件不存在 …，Xposed 不启用` | 没推 config.json，或路径不是 `<virtual>/cache/xposed/` |
| `[config] 不是合法 JSON …` | 手写配置语法错（多/少逗号），消息里带异常位置 |
| `[config] 不支持的 apiVersion N` | 不是 1 |
| `[config] modules[i] 的 "id" 缺失或非法` | 该条被跳过，其余照常 |
| `[scope] 没有模块命中本进程` | 配置读到了但 scope 不匹配 —— 看下一行每个模块的 `-> 命中/跳过` |
| `[id][loader] APK 缺失，期望路径 …` | `apk` 字段与真实文件名不一致 |
| `[id][loader] 没有可用入口（assets/xposed_init 缺失或为空）` | APK 不是 Xposed 模块 / 清单被删 |
| `[id][loader] 忽略非法入口类名 …` | 清单里有手写错误（路径、空格、`.java` 后缀） |
| `[id][loader] 入口类加载失败 …（NoClassDefFoundError <- ClassNotFoundException）` | **最常见**：模块用到了 api82 里没有的符号，或类名写错 |
| `[id][loader] handleLoadPackage 抛异常 …` | 模块入口自己抛异常（异常链会打全） |
| `[id][hook] 本次新增 hook 目标 0 个` | 模块跑完了但一个 hook 都没挂 —— 通常还是 api 不兼容或作用域判断提前 return |
| `[id][loader] 实现了 IXposedHookInitPackageResources…` | 资源替换不支持，该入口不调用 |
| `LSPlant refused to hook <member>` | 目标已被别人 hook，或 ART 层签名变了 |

`XposedHookEngine.hookedMethodCount()` 可以看当前进程挂了多少个目标方法。
管理界面里点一个模块会显示同样信息的汇总（并支持一键复制）。

### 5.1 「模块加载不了」的高频原因

1. **`SecurityException: Writable dex file '…' is not allowed.`**
   ART 的 `DexFile.openDexFileNative` 拒绝**可写**的 dex 文件（进来先 `access(W_OK)`）。
   模块 APK 从外部推/导入时权限通常是 `0664`，必须先去掉写位。
   - 导入时会 chmod 成 `0444`（`XposedModuleManager.importModule`）；
   - 运行期还有兜底 `XposedModuleLoader.ensureReadableDex`：chmod 不生效就复制一份到
     `cache/xposed/dex/<id>/` 再加载（那目录是我们自己建的，权限可控）。
   - 手工 `adb push` 进来的 APK 会走运行期兜底，日志里能看到
     `已把 APK 设为只读（ART 要求）` 或 `已复制到 …`。
2. **`EACCES` 解压 native 库**（旧版本 bug，已修）。原因是上次把 `.so` chmod 成 `0444`
   后，下次 `new FileOutputStream(target)` 直接写不进去。现在解压前先 `delete()`，
   且**单个 .so 失败不再中断整轮**。
3. **API 版本对不上**（界面上显示为 `API 93（高于框架的 82，可能加载失败）`）。
   模块按 LSPosed 的扩展 API 编译，用到了 api82 没有的类/方法 → 入口 `NoClassDefFoundError`。
4. **模块用了 api82 里本框架没实现的方法**（历史遗留）。已在 api82 对齐时补齐
   `findAndHookMethod` 家族、`getXposedVersion()` 的 int 返回、`Set<Unhook>` 返回等；
   若还有缺失，日志里会是 `NoSuchMethodError: …`。
5. **作用域没命中**：`scope.processes` 写得太窄。访客进程名不一定以包名开头
   （多开时是宿主包名加后缀），只写 `:remote` 反而更稳。

### 5.2 关于 `W Bundle: ... at XposedApkMetadata.metaString`

这是**无害噪音**，已消除。`Bundle.getString()` 在类型不符时会调 `typeWarning`
打一条带完整调用栈的警告（模块把 `xposedminversion` 写成 int 而不是字符串时命中）。
改用 `Bundle.get()` 取值后不再触发。

### 5.2.1 `NoSuchMethodError ... kotlin.jvm.internal.Intrinsics.e(...)` 是什么

```
NoSuchMethodError: No static method e(Ljava/lang/Object;Ljava/lang/String;)V
  in class Lkotlin/jvm/internal/Intrinsics;
  (declaration of 'kotlin.jvm.internal.Intrinsics' appears in .../base.apk)
```

**括号里那句是关键：`appears in .../base.apk` = 宿主 APK。** 模块自带了一份打了 R8 的
Kotlin 标准库（`Intrinsics.checkNotNull` 被改名成 `e`），但标准 `DexClassLoader` 是
parent-first，先用到了宿主里那份**混淆结果不同**的版本 → 模块的调用点找不到方法。

两层修复，缺一不可：

1. **子优先类加载器**（`XposedModuleClassLoader`）：模块自己的类先查自己的 dex。
   这条解决「模块打包了 kotlin」的情况。
2. **`gradle/consumer-rules.pro` 保留 kotlin 公开 API 的名字**：解决「模块没打包 kotlin、
   直接用宿主那份」的情况。没有这条 keep 规则，宿主 release 包里的
   `kotlin.jvm.internal.Intrinsics` 会被 R8 改名，任何 Kotlin 模块按官方签名调用都崩。
   **debug 包不跑 R8 所以不会复现，只有 release 包才会** —— 这是最容易漏掉的一条。

### 5.2.2 为什么类加载器不用 `getClassLoadingLock`

`ClassLoader.getClassLoadingLock(String)` 是 **libcore 的 bootclasspath-only 方法，
android.jar 里没有导出**。写了它本地 `javac -cp android.jar` 能过（JDK 的 `java.lang.*`
会顶上），但 AGP 编译直接 `找不到符号`。

`XposedModuleClassLoader` 因此用**按类名分片的静态锁表**（16 把，
`hashCode & 0x7fffffff % 16`）：既不随类数量增长，又避免了 `synchronized(this)` 的
全局串行（加载 A 的过程中可能触发加载 B，全局锁会让两个线程互等）。

用到的 `ClassLoader` 成员只有 `loadClass` / `findClass` / `findLoadedClass` /
`resolveClass`，四个都在 android.jar 里。

### 5.2.3 `NoSuchMethodError: ambiguous method ...#setAccessible` 是什么

**已修**。模块调 `XposedHelpers.callMethod(obj, "setAccessible", true)` 这类「只给值、
不给签名」的入口时，`AccessibleObject.setAccessible` 在 android.jar 里有**两个**重载：

```
public void setAccessible(boolean)
public static void setAccessible(AccessibleObject[], boolean)
```

旧实现在「按名字找到多个重载」时直接抛 `ambiguous`，于是 `top.sacz.xphelper` 的每个
HookItem 都失败一次，最终 `[hook] 新增 0 个` —— 模块看起来加载成功，实际一个 hook 都没挂。

现在 `findMethodBestMatch` / `callMethod` 按 api82 语义解析：先精确匹配，失败就沿继承链
找「参数个数相同、且每个实参都能赋给对应形参」的第一个（含基本类型装箱匹配）。

### 5.2.4 为什么日志里看不到「每个类来自哪里」了

模块一启动会加载上万个类（okhttp2 / fastjson2 / compose …），逐类打
`class xxx <- 模块 dex` 会把 logcat 彻底淹没，真正的错误反而找不到。
现在只累计计数，模块装载完打一行：

```
[tim._3.3-release][loader] 模块 dex 命中 1204 个类，回退宿主 37 个
```

### 5.3 目录里为什么会多一个 `dex/<id>/`

只在 APK 无法就地 chmod 时出现（只读挂载等极端情况），里面是 APK 副本。
`odex/` 不能放它：那是 `DexClassLoader` 的 dex 输出目录，塞 `.apk` 会被 ART 当待优化产物扫。

---

## 6. 管理 API（宿主 UI 用）

`app` 模块的 `XposedManagerActivity` 不自己碰文件与 JSON，一律走
`xin.micro.blackbox.xposed.manage.XposedModuleManager`：

| 方法 | 作用 |
|---|---|
| `getModules()` | 列出配置里的模块（含停用 / APK 缺失 / 无效），按 id 排序 |
| `importModule(String id, InputStream apk)` | 校验 `assets/xposed_init` → 复制到 `<id>.apk` → 写 config |
| `setModuleEnabled(String id, boolean)` | 只改 `modules[].enabled` |
| `removeModule(String id)` | 删条目 + 删 APK + 清 `lib/<id>` `odex/<id>` |
| `setModuleScope(id, packages, processes)` | 两个列表都空时写成 `"scope": "all"` |
| `getScopePackages(id)` / `getScopeProcesses(id)` | 读回原始列表（UI 编辑用） |
| `deriveId(fileName)` | 由 APK 文件名推出合法 id |

三段值得单独说明的实现细节：

1. **启用状态只存 `modules[].enabled`，不改文件名。** 这跟插件系统
   （`<id>.zip` ↔ `<id>.zip.disable` 改名）不同，别照抄插件的实现方式：
   运行期 `XposedConfig.resolveFor()` 先看 `enabled`、再看 scope，改名的 APK
   反而会被当成「配置里不存在的孤儿文件」。
2. **`config.json` 用原样读写（[XposedConfigJson](src/main/java/xin/micro/blackbox/xposed/config/XposedConfigJson.java)），不是
   解析后重写。** 解析器（`XposedConfigParser`）只关心「能不能用」，会把坏条目丢掉；
   编辑必须保住所有看不懂的字段，否则管理界面点一次开关就把用户手写的内容抹了。
   写盘走 `config.json.tmp` + `renameTo` 原子替换，避免访客进程读到半个 JSON。
3. **写配置前先把 APK 落盘。** 反过来的话，配置里会出现「指向不存在 APK 的条目」，
   运行期每次启动都打一条 `apk missing` 警告。导入失败时临时文件与 APK 都会被删掉。

> `XposedModuleManager` 的所有方法都在主线程调用、只做本地文件与 JSON 操作，没有跨进程
> 调用。单个 APK 上限 128MB。

---

## 7. 依赖方向

```
box-client → box-xposed → box-native (lsplant)
                        → box-share  (BEnvironmentX / FileUtils)
app       → box-xposed   （管理界面直接用 XposedModuleManager）
app       → Bcore → …
```

**不许**反向：box-xposed 不能依赖 box-client。需要访客包名/进程名时由调用方传参
（`XposedSupport.install(packageName, processName, classLoader, appInfo)`）。
`XSharedPreferences` 找模块配置时因此不查 `BClient`，而是直接扫
`<virtual>/data/user/*/<pkg>/shared_prefs/`。

`app` 对 `box-xposed` 必须显式声明 `implementation`：box-client 对它是
`implementation` 依赖、不会传递，只写 `:Bcore:box-client` 在管理界面里会编译不过。
