# Plugin Example（插件模板）

最小的可运行插件，用来演示插件系统的全部约定。开新插件时直接复制整个目录。

## 使用步骤

```bash
cp -r plugins/plugin-example plugins/plugin-myplugin
```

然后改四处：

| 位置 | 改成 |
| --- | --- |
| `build.gradle` 的 `ext.pluginId` | 新插件 id，如 `myplugin` |
| `build.gradle` 的 `android.namespace` | 你的包名 |
| `src/main/java/com/example/plugin/` 目录名与 `package` 语句 | 你的包名 |
| `src/main/plugin/boxplugin.json` 的 `id` / `name` / `mainClass` | 新 id、显示名、入口全类名 |

再把新模块 `include` 进 `settings.gradle`（照抄 `:plugin-example` 那组，并把
`projectDir` 指向 `plugins/plugin-myplugin`）。

有 native 代码时还要同步 `native-lib.cpp` 里的 JNI 符号名
（`Java_<包名下划线化>_Entry_native_1hello`）与 `CMakeLists.txt` 的 `add_library` 名。

## 构建

```bash
./gradlew :plugin-example:packagePlugin
```

产物：`plugins/plugin-example/build/outputs/plugin/example.zip`。

```
boxplugin.json
classes.dex
lib/arm64-v8a/libexample.so
```

从宿主 App 的插件管理页导入；新导入的插件在下一个虚拟客户端进程启动时加载。

## 这个模板展示了什么

- `Entry implements BlackBoxPlugin`，`onLoad(File pluginDir)` 从解包目录里 `System.load`
  自带 so，并调一次 JNI 方法打日志——验证「native 库随 zip 下发、onLoad 时加载」链路。
- `onEvent` 把四个 `PluginEvent` 全部打印一遍，可以直接对着 logcat 看事件顺序与参数。
- `CMakeLists.txt` 里注释了接 Dobby 的方法（真要 inline hook 时参考 `plugin-kirito`）。

## 三条硬约定

1. **只用 `compileOnly` 依赖宿主模块。** 插件 dex 跑在宿主的 `DexClassLoader` 里，若把
   `box-client` / `box-native` 打进插件，就会出现两份 `BlackBoxPlugin`，与宿主
   `PluginManager` 的类型不匹配，加载时抛异常。
2. **不能混淆。** 宿主按 `boxplugin.json` 的 `mainClass` 字符串反射加载入口类，
   `minifyEnabled` 必须恒为 `false`（`gradle/plugin-common.gradle` 已固定）。
3. **插件 id 必须等于 zip 文件名。** `PluginManager` 会校验，不一致直接拒绝加载。

## 接口

API version 严格等于 `1`（见 `PluginManager.API_VERSION`）。`onEvent` 的四个事件：

- `ON_CLIENT_INIT`：args[0] = `ClientConfig`
- `ON_CLIENT_BIND_APPLICATION`：args[0] = 包名，args[1] = 进程名
- `AFTER_APPLICATION_CREATE`：args[0] = 包名，args[1] = 进程名，args[2] = 访客 `Application`。
  要访问访客 APK 的类必须用 `application.getClassLoader()`。
- `ON_PREPARE_PROXY`：args[0] = 代理 Class，args[1] = 真实 Class

插件**没有 unload 回调**；`onLoad` 返回 `false` 会被宿主直接丢弃且不重试。
