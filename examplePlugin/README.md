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

Plugins have no unload callback. Removing an installed archive cleans the staged ZIP and
extracted cache directory; a running virtual process must be restarted to release its class
loader and native library.