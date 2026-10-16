# Example BlackBox Plugin

Build the distributable plugin archive with the `packagePlugin` Gradle task. The output is
`examplePlugin/build/outputs/plugin/examplePlugin.zip`.

The ZIP contains `boxplugin.json`, `classes.dex`, and the native libraries under
`lib/arm64-v8a/`, including `libexample.so` and its `libdobby.so` dependency. Import the ZIP
from the app's Plugin Manager; newly imported plugins are loaded when a virtual client process
starts. The JNI example installs a Dobby inline hook and reports the replacement greeting.

API version 1 plugins implement `BlackBoxPlugin`. `onLoad(File pluginDir)` receives the
extracted plugin directory. Override `onEvent(PluginEvent, Object...)` to receive:

- `ON_CLIENT_INIT`: one argument, the `ClientConfig` passed to `BClient.initProcess`.
- `ON_CLIENT_BIND_APPLICATION`: two arguments, package name and process name passed to
  `BClient.bindApplication`.
- `AFTER_APPLICATION_CREATE`: three arguments — package name, process name, and the guest
  `Application` (its `onCreate` has already run). To hook a class that lives in the guest APK
  (e.g. `com.tencent.mobileqq.*`) use `application.getClassLoader()`; `Class.forName` from the
  plugin's own class loader cannot see guest classes.
- `ON_PREPARE_PROXY`: two `Class` arguments, the generated proxy class and the real class it
  impersonates.

`TencentCompat` is the reference for the guest-class-loading pattern. It resolves the target
class through the guest `Application.getClassLoader()` and retries on the main thread when the
class is not on the guest dex path yet (hardened shells that mount dex in `onCreate`). When the
guest loader cannot resolve the class by its literal name — i.e. the name has been obfuscated —
it falls back to `DexKitScanner`, which uses DexKit to find the target in the guest APK.

## DexKit

DexKit (`org.luckypray:dexkit:2.2.0`) is declared in `Bcore/box-native/build.gradle` as an `api`
dependency, so both its Java classes (`org.luckypray.dexkit.*`) and its native library
(`jni/<abi>/libdexkit.so`) are packaged into the host APK and are visible to plugins at compile
and run time. Plugins get it through their existing `compileOnly project(':Bcore:box-native')`
dependency and can `import org.luckypray.dexkit.*` directly.

Two things to know when using it:

- **The native library is not loaded automatically.** DexKit 2.2.0 contains no
  `System.loadLibrary` call of its own, so `System.loadLibrary("dexkit")` must run before the
  first query. `xin.micro.blackbox.dexkit.DexKitCompat` does this for you: every factory method
  calls `DexKitCompat.loadLibrary()` first, and `createForApplication(Application)` builds a
  bridge from the guest class loader (falling back to `ApplicationInfo.sourceDir`).
- **Building a bridge parses the whole APK.** It is expensive and holds native memory, so create
  it off the main thread and cache it; `DexKitBridge` is `Closeable` and
  `DexKitCompat.closeQuietly(bridge)` is the safe cleanup. `DexKitScanner` in this example keeps
  one cached bridge per guest APK path.

`DexKitScanner.findChannelSendMessage(Application)` demonstrates the API: it searches the
`com.tencent.mobileqq` package for methods named `sendMessage` with the parameter types
`(String, byte[], long)` and a `void` return type, logs every candidate's signature, and prefers
the one declared in `com.tencent.mobileqq.channel`.

Plugins have no unload callback. Removing an installed archive cleans the staged ZIP and
extracted cache directory; a running virtual process must be restarted to release its class
loader and native library.