# xDL（vendored）

[hexhacking/xDL](https://github.com/hexhacking/xDL) 的原样副本，**未做任何修改**。

- 版本：2.4.0（upstream commit `1e0b625`）
- 许可证：MIT，见 `LICENSE`
- 用途：本仓库唯一的 `dlopen`/`dlsym`/`dl_iterate_phdr` 增强实现，经
  `src/main/jni/common/xdl-bridge.c` 统一收口后再被各模块使用。

## 为什么不用 `dlopen` / `dlsym`

Android 7 起 linker 有命名空间（classloader-namespace）：APEX / 系统私有路径下的库
（典型是 `/apex/com.android.art/lib64/libart.so`）**不在应用命名空间里**，按名字或
绝对路径 `dlopen` 都会被拒绝：

```
W linker: library "/apex/com.android.art/lib64/libart.so" ...
          is not accessible for the namespace: [name="clns-10", ...]
```

xDL 绕开 linker：自己解析 `/proc/self/maps` + ELF 的 `.dynamic` / `.symtab` /
`.gnu_debugdata`，因此能拿到 hidden visibility 的 C++ 内部符号（例如 ART 的
`art::JavaVMExt::SetCheckJniEnabled`）—— 这正是 `plugin-xposed` 关 CheckJNI 需要的。

## 升级方式

```
rm -rf Bcore/box-native/xDL
git clone --depth 1 https://github.com/hexhacking/xDL.git /tmp/xDL
cp -r /tmp/xDL/xdl/src/main/cpp/*.{c,h} Bcore/box-native/xDL/
mkdir -p Bcore/box-native/xDL/include
cp /tmp/xDL/xdl/src/main/cpp/include/xdl.h Bcore/box-native/xDL/include/
cp /tmp/xDL/LICENSE Bcore/box-native/xDL/LICENSE
```

然后同步更新本文件里的版本号与 commit。
