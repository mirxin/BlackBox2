# :Bcore:lib-lsplant — LSPlant AAR 模块

> 这是仓库里最特殊的一个模块：**没有 `src/` 目录、没有任何源码**，只有一个预编译 AAR。
> 它的存在只是把 `lsplant-6.4-331-standalone.aar`（LSPlant，ART Hook 库）包装成一个可被
> Gradle / prefab 消费的 project 依赖，供插件的 Java 层 Hook 使用。

配置来源：[`../../../Bcore/lib-lsplant/build.gradle`](../../../Bcore/lib-lsplant/build.gradle)。

---

## 职责 / 定位

- 提供 **LSPlant**（ART method Hook 库，`6.4-331-standalone` 版本）给插件侧使用。
- 被 `:Bcore:box-native` 以 `implementation project(':Bcore:lib-lsplant')` 依赖；
  `box-native` 的 CMake 通过 `find_package(lsplant REQUIRED CONFIG)` 链接
  `lsplant::lsplant` 到 `libvmcore.so`。
- 插件若要 Hook Java 方法，使用 LSPlant（与 Dobby 用法并列，见
  [20-java/06-plugin-system.md](../20-java/06-plugin-system.md)）。

### build.gradle 全文（8 行，无 `plugins{}` / `android{}` 常规块）

```groovy
android {
    buildFeatures {
        prefab = true
    }
}

configurations.maybeCreate("default")
artifacts.add("default", file("lsplant-6.4-331-standalone.aar"))
```

| 行 | 作用 |
|---|---|
| `Bcore/lib-lsplant/build.gradle:2-4` | `buildFeatures.prefab = true`——让 AAR 里的 prefab 包（`modules/lsplant`）能被 CMake `find_package(lsplant)` 找到 |
| `Bcore/lib-lsplant/build.gradle:7` | `configurations.maybeCreate("default")`——建一个可被其它 project 消费的 `default` 配置 |
| `Bcore/lib-lsplant/build.gradle:8` | `artifacts.add("default", file("lsplant-6.4-331-standalone.aar"))`——把本地 AAR 作为该配置的唯一产物发布 |

目录内容：`build.gradle`、`lsplant-6.4-331-standalone.aar`（约 310 KB）、`README.md`、
`build/`（构建产物）。**没有 `src/main/`，源码规模 0。**

---

## 硬约束 / 陷阱

- **仅供插件使用，主项目（`Bcore`）内禁止使用**（[`../../../DEVELOPER.md`](../../../DEVELOPER.md)）：
  > 「lsplant 是供插件使用的，在主项目(Bcore)内极其不建议(禁止)使用（如果有调试需要可以临时使用）」

  原因：BlackBox 主框架的 Hook 是**native binder 拦截 + Native 后端**（`NativeBinderRegistry` /
  `BinderMethodHook` + Dobby/ShadowHook/ByteHook）这套机制，LSPlant 是另一套 ART 层面的
  method Hook，引入它会带来 ART 内部结构的额外复杂度与冲突风险；调试可临时使用。
- `vmpreload.so` 刻意**不**链接 lsplant/xz（避免在没有 ART 的 guest 原生进程里解析 ART 符号）；
  lsplant 只挂在 `libvmcore.so` 一侧（`find_package(lsplant REQUIRED CONFIG)` +
  `target_link_libraries(vmcore ... lsplant::lsplant)`）。见 [box-native.md](./box-native.md)。
- 这是纯二进制依赖，不要试图在这里找 Java/Kotlin 源码；改 LSPlant 版本要替换
  `lsplant-6.4-331-standalone.aar` 并核对 prefab 包名与版本。
- 见 [`../../../Bcore/box-native/src/main/java/xin/micro/blackbox/lsplant/WARN.md`](../../../Bcore/box-native/src/main/java/xin/micro/blackbox/lsplant/WARN.md)
  （Java 桥的使用限制记录）。

---

## 延伸阅读

- 插件系统：[20-java/06-plugin-system.md](../20-java/06-plugin-system.md)、[40-plugins/README.md](../40-plugins/README.md)
- vmcore / lsplant 实现：[30-native/08-vmcore-and-lsplant.md](../30-native/08-vmcore-and-lsplant.md)
- 宿主消费方：[box-native.md](./box-native.md)
- 硬规则：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
- 知识库：[`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §1（「`Bcore/lib-lsplant/` LSPlant 依赖封装，仅供插件使用」）、§5
