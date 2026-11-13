# 模块依赖与分层

实际分层（以 `settings.gradle` / 各 `build.gradle` 为准）：

```
app        -> Bcore, box-share, box-client
Bcore      -> android-mirror, box-share, box-client, box-native
box-client -> android-mirror, box-share, box-native
box-share  -> android-mirror
box-native -> android-mirror, lib-lsplant

插件（plugins/，只 compileOnly 依赖宿主）：
plugin-*   -> box-share, box-client, box-native
```

依赖方向必须单向：`box-share` 是最底层（插件 ABI 与 `ProcessCore` 都在这里），
它**不能**依赖 `box-client`；`box-client` 不能依赖任何插件。

## Xposed 去哪了

Xposed 支持曾经是核心模块 `Bcore/box-xposed`（被 box-client 依赖）。现在它是
`plugins/plugin-xposed` 一个**普通插件**：

- 宿主里不再有任何 `xin.micro.blackbox.xposed.*` / `de.robv.android.xposed.*`；
- 插件通过 `PluginEvent.BEFORE_APPLICATION_CREATE` 拿访客 `ClassLoader` 自己装模块，
  通过 `PluginApi.registerUi(...)` 注册管理界面；
- 因此 `box-client` 不再需要 `implementation project(':Bcore:box-xposed')`，
  `app` 也不再需要它 —— 界面对宿主来说就是一个「插件页面」。

代价（已知且可接受）：Xposed 模块的加载器和 `de.robv.android.xposed.*` API 现在住在
插件 dex 里，**插件没启用 / 没安装 = Xposed 完全没有**。这是插件化的本意。

详见 [`docs/struct/40-plugins/04-plugin-xposed.md`](../docs/struct/40-plugins/04-plugin-xposed.md)
与 `plugins/plugin-xposed/`。

## lsplant 与插件

`DEVELOPER.md` 规定「lsplant 只给插件用，主项目内禁止使用」。这条规则现在**没有例外**：

- `plugins/plugin-xposed/.../hook/XposedHookEngine.java` 是唯一 import
  `xin.micro.blackbox.lsplant.*` 的插件类（收敛在单个文件里）；
- 其它插件也可以直接用 lsplant（`compileOnly project(':Bcore:box-native')`），
  例如 `plugin-kirito` 的 `ClassNameCompat`；
- 宿主核心（`Bcore/`、`app/`）里**不得**再出现 lsplant 调用。

## 新增模块

后续新增模块请挂在叶子一侧，不要反向依赖 `box-client`。
