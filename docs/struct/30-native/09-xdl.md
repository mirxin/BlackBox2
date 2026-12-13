# 09 — xDL（`Bcore/box-native/xDL` + `common/xdl-bridge.c`）

> [hexhacking/xDL](https://github.com/hexhacking/xDL) 是 `dlopen` / `dlsym` /
> `dl_iterate_phdr` 的增强实现。本仓库把它原样 vendored 进 `Bcore/box-native/xDL/`
> （MIT，版本 2.4.0），再由 `common/xdl-bridge.c` 统一收口。
>
> **硬规则：本仓库任何模块都不直接调 `dlopen` / `dlsym` / `dl_iterate_phdr`，
> 也不直接调 `xdl_*`。一律走 `common/xdl-bridge.h` 的 `box_xdl_*`。**

---

## 为什么需要它

两条真机踩出来的限制，任何一条都足以让 `dlopen` / `dlsym` 不可用：

### 1. linker 命名空间

Android 7 起 linker 有 classloader-namespace。APEX / 系统私有路径下的库**不在应用
命名空间里**，按名字和绝对路径 `dlopen` 都会被拒：

```
W linker: library "/apex/com.android.art/lib64/libart.so" ...
          is not accessible for the namespace: [name="clns-10", ...]
```

插件自己的 so 更极端：`System.load(绝对路径)` 会给它建**独立命名空间**，连宿主的
`libvmcore.so` 都不在里面。所以插件要用 xDL 时必须**把 xDL 编进自己的 so**
（`plugins/plugin-xposed/src/main/cpp/CMakeLists.txt` 就是这么做的，与
`plugin-kirito` 直接编入 Dobby 同理）。

### 2. hidden 符号不在 `.dynsym`

系统库（尤其 ART）用 hidden visibility 编译，C++ 内部符号不在 `.dynsym`（那是给
linker 用的导出表），只在 `.symtab` 或 `.gnu_debugdata`（xz 压缩的裸 ELF）里。
`dlsym` 只查 `.dynsym`，所以永远拿不到。

`.symtab` 还有个额外的坑：**它只存在于磁盘文件**。`e_shoff` 指向文件尾部，那些页
不属于任何 `PT_LOAD`，进程内存里根本没有映射 —— 按 `bias + e_shoff` 去读就是
SIGSEGV。xDL 内部是按需 `mmap` 文件的，这也是不能自己手写这套解析的原因。

xDL 的 `xdl_sym` 查 `.dynsym`，`xdl_dsym` 查 `.symtab` + `.gnu_debugdata`。

---

## 桥接层 API（`common/xdl-bridge.h`）

| 函数 | 说明 |
|---|---|
| `box_xdl_open(name, flags)` | 打开已加载的库。默认用 `XDL_DEFAULT`（不触发真正的 dlopen） |
| `box_xdl_close(handle)` | 关闭。返回 xDL 内部的 linker handle（`FORCE_LOAD` 时才非 NULL），原样透传 |
| `box_xdl_sym(h, sym, size)` | **先 `.dynsym` 后 `.symtab`/`.gnu_debugdata`** —— 绝大多数场景用这个 |
| `box_xdl_sym_export(h, sym, size)` | 只查 `.dynsym`（快） |
| `box_xdl_sym_hidden(h, sym, size)` | 只查 `.symtab`/`.gnu_debugdata`（慢，会读文件、可能解 xz） |
| `box_xdl_lookup(name, sym, size)` | 一次完成 open + sym + close，低频调用用 |
| `box_xdl_lookup_export` / `box_xdl_lookup_hidden` | 同上，指定查哪张表 |
| `box_xdl_address_info(addr, info)` | 地址反查所属库与最近符号，能反查到 hidden 符号（`dladdr` 不能） |
| `box_xdl_iterate(cb, data, flags)` | 遍历已加载 so。传 `XDL_FULL_PATHNAME` 才有绝对路径 |
| `box_xdl_is_loaded(name)` | 该 so 是否已加载（按 basename 比较） |

**查找顺序是固定的**（`box_xdl_sym` 内部先 export 后 hidden）：`.dynsym` 便宜且覆盖
绝大多数符号，`.symtab` 要读文件、`.gnu_debugdata` 还要解 xz。反过来会让每次查询都
去碰磁盘。

**高频路径请自己 `box_xdl_open` 拿句柄复用**：`box_xdl_lookup` 每次都 open/close，
适合低频调用。

### `xdl_addr` 的 `cache` 参数不能传 NULL

```c
int xdl_addr4(void *addr, xdl_info_t *info, void **cache, int flags) {
  if (NULL == addr || NULL == info || NULL == cache) return 0;
  ...
  *(xdl_t **)cache = handle;   // 会解引用并挂句柄
```

`box_xdl_address_info` 内部用函数级 `static void *cache` 满足它。缓存里的句柄由 xDL
自己持有，本层不释放（反查目标是常驻 so，没有释放时机）。

---

## 构建接入

### 宿主（`Bcore/box-native/src/main/jni/CMakeLists.txt`）

```cmake
set(XDL_SOURCE_DIR ${CMAKE_SOURCE_DIR}/../../../xDL)
file(GLOB XDL_SOURCES CONFIGURE_DEPENDS "${XDL_SOURCE_DIR}/*.c")
add_library(box_xdl STATIC ${XDL_SOURCES})
target_include_directories(box_xdl PUBLIC ${XDL_SOURCE_DIR} ${XDL_SOURCE_DIR}/include)
```

编成 **STATIC** 后链进 `vmpreload` 与 `vmcore` 两个 target。`common/` 是 glob 收集的，
`xdl-bridge.c` 放进去就自动参与编译。

### 插件（`plugins/plugin-xposed/src/main/cpp/CMakeLists.txt`）

插件有**独立命名空间**，必须自己编一份：

```cmake
set(XDL_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../Bcore/box-native/xDL)
```

（`src/main/cpp` → 插件模块 → `plugins` → 仓库根 = 4 层，再进 `Bcore/box-native/xDL`。
与 `plugin-kirito` 找 Dobby 的路径同款。）

### xz 不需要链接

`xdl_lzma.c` 在**运行期**从 `/system/lib64/liblzma.so` 动态取符号（不是编译期依赖），
所以 CMake 里不需要 `find_package(xz)`，插件也不需要 xz prefab 包。

---

## 升级 xDL

见 `Bcore/box-native/xDL/README.md`。要点：整目录替换 + 同步版本号，**不要修改
vendored 源码**（改了以后升级要重新对 diff）。当前版本 2.4.0。

---

## 排查

| 日志 | 含义 |
|---|---|
| `W VmCore: xdl: unable to open libxxx.so` | 库不在这个进程里（或名字写错）。先确认 `box_xdl_is_loaded` |
| `W VmCore: xdl: symbol xxx not found in libyyy.so` | 库在、符号不在：版本不匹配或符号名写错 |
| `W linker: ... is not accessible for the namespace` | 有人绕过 bridge 直接 `dlopen` 了 —— 改回 `box_xdl_*` |

---

## 延伸阅读

- [README.md](./README.md) — Native 层总览
- [08-vmcore-and-lsplant.md](./08-vmcore-and-lsplant.md) — `libvmcore.so` 的 JNI 入口
- [04-plugin-xposed.md](../40-plugins/04-plugin-xposed.md) — 用 xDL 关 CheckJNI 的实战
