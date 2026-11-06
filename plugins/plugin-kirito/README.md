# Kirito

针对 QQ（`com.tencent.mobileqq`）的检测修补插件。

## 构建

```bash
./gradlew :plugin-kirito:packagePlugin
```

产物：`plugins/plugin-kirito/build/outputs/plugin/kirito.zip`（zip 文件名必须等于插件 id）。

zip 内容：

```
boxplugin.json
classes.dex
lib/arm64-v8a/libkirito.so
lib/arm64-v8a/libc++_shared.so     # Dobby 以 shared 形式编进来
```

从宿主 App 的插件管理页导入该 zip；新导入的插件在下一个虚拟客户端进程启动时加载。

## 代码结构

| 文件 | 作用 |
| --- | --- |
| `Entry.java` | 插件入口。`onLoad` 加载 native 库、安装 `ClassNameCompat`；`onEvent` 里按包名分发到各 `QQCompatN` |
| `ClassNameCompat` | `ON_PREPARE_PROXY` 时记录「代理类 → 真实类」映射，供后续按真实名字找类 |
| `TencentCompat` | 访客类加载的参考实现：先用 `guestApplication.getClassLoader()` 按名字查，查不到（类名被混淆）再用 `DexKitScanner` 在访客 APK 里兜底搜索 |
| `DexKitScanner` | DexKit 封装，按方法签名/字符串在访客 dex 里定位目标，按 APK 路径缓存 bridge |
| `QQCompat1..7` | 各个具体的 QQ hook 点，每个一个类，互不依赖 |
| `ObjectCompat` | 备用实现，当前未启用（`Entry.onLoad` 里被注释） |

`src/main/cpp/native-lib.cpp` 是一个最小的 Dobby inline hook 演示，保留下来是为了验证
「zip 里的 so 能被 `onLoad` 加载并成功 hook」这条链路。

## 开发约定

- **只用 `compileOnly` 依赖宿主模块。** 插件 dex 运行在宿主的 `DexClassLoader` 里，若把
  `box-client` / `box-native` 打进插件，会出现两份 `BlackBoxPlugin`，与宿主 `PluginManager`
  的类型不匹配。
- **不能混淆。** 宿主按 `boxplugin.json` 的 `mainClass` 字符串反射加载 `Entry`，所以
  `minifyEnabled` 恒为 `false`（`gradle/plugin-common.gradle` 已固定）。
- **改包名要同步四处**：`namespace`、java 包名、`boxplugin.json.mainClass`、
  `native-lib.cpp` 里的 `Java_..._nativeHello` 符号名。

## DexKit

DexKit（`org.luckypray:dexkit:2.2.0`）由 `Bcore/box-native` 以 `api` 依赖引入，因此它的
Java 类（`org.luckypray.dexkit.*`）和 native 库（`libdexkit.so`）都会进宿主 APK，插件靠
现成的 `compileOnly project(':Bcore:box-native')` 即可直接 `import`。

两点注意：

- **native 库不会自动加载。** DexKit 2.2.0 自己不调 `System.loadLibrary`，首次查询前必须
  先 `System.loadLibrary("dexkit")`。`xin.micro.blackbox.dexkit.DexKitCompat` 已封装好：
  每个工厂方法都会先 `DexKitCompat.loadLibrary()`，`createForApplication(Application)` 会用
  访客 ClassLoader 建 bridge（失败回落到 `ApplicationInfo.sourceDir`）。
- **建 bridge 会解析整个 APK。** 开销大且占 native 内存，务必放到子线程并缓存；
  `DexKitBridge` 是 `Closeable`，用 `DexKitCompat.closeQuietly(bridge)` 释放。
  `DexKitScanner` 按 APK 路径缓存了一个 bridge。

## 接口

API version 1 插件实现 `BlackBoxPlugin`。`onLoad(File pluginDir)` 拿到解包后的插件目录
（含 `classes.dex`、`lib/arm64-v8a/`、`boxplugin.json`）。重写
`onEvent(PluginEvent, Object...)` 可收到四个事件：

- `ON_CLIENT_INIT`：args[0] = `ClientConfig`。
- `ON_CLIENT_BIND_APPLICATION`：args[0] = 包名，args[1] = 进程名。
- `AFTER_APPLICATION_CREATE`：args[0] = 包名，args[1] = 进程名，args[2] = 访客 `Application`。
  要 hook 访客 APK 里的类（如 `com.tencent.mobileqq.*`）必须用
  `application.getClassLoader()`；插件自己的 `Class.forName` 看不到访客的类。
- `ON_PREPARE_PROXY`：args[0] = 生成的代理类，args[1] = 被代理的真实类。

插件**没有 unload 回调**。移除已安装的插件只会清理暂存的 zip 和解包缓存；正在运行的虚拟
进程必须重启才能释放它的 ClassLoader 与 native 库。
