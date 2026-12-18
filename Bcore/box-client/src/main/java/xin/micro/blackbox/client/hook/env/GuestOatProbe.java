package xin.micro.blackbox.client.hook.env;

import android.content.pm.ApplicationInfo;
import android.os.Build;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * 诊断：访客 APK 的 oat/vdex 产物在不在、ART 到底有没有用上。
 *
 * <p>BlackBox 让访客直接用真实 APK（{@code /data/app/~~xxx/base.apk}）当 dex location，
 * ART 于是会去找同目录下的 {@code oat/<isa>/base.odex|.vdex}。这些文件会被路径重定向
 * 映射进虚拟树（打不开），访客只能读 APK 内 dex。
 *
 * <p><b>注意</b>：{@code /data/app/~~<hash>/<包名>-<后缀>/oat} 曾被放行以复用系统产物，
 * 但会让 ART 的 {@code DexFile.mInternalCookie[0]} 变成非 0 的 {@code OatFile*}；
 * 按旧版布局（cookie[0] 是 DexFile*）写的访客 native 校验会解引用崩溃
 * （{@code com.calvin.sigcheck} 的 checkMemDex 就是，见 AGENTS_MEMORY.md §4.3.1）。
 * 该放行**已回退**，本探针保留用于确认 ART 确实退回了读 APK（{@code oat mappings=0}）。
 *
 * <p>三级收益从高到低：
 * <ol>
 *     <li>odex 的编译代码被映射（{@code /proc/self/maps} 里有 {@code r-xp} 的 oat 段）；</li>
 *     <li>vdex-only（无编译代码，但带已验证的 class status + quickened 指令）；</li>
 *     <li>读 APK 内 dex（解释执行，也就是本次改动前的状态）。</li>
 * </ol>
 *
 * <p>只做日志，任何异常都吞掉，绝不参与启动流程。
 */
public final class GuestOatProbe {

    private static final String TAG = "GuestOatProbe";

    /**
     * oat 目录名用的指令集：arm64 / arm / x86 / x86_64。
     */
    private static final String ISA = instructionSetDir();

    private GuestOatProbe() {
    }

    public static void dump(ApplicationInfo info, ClassLoader guestClassLoader) {
        // 默认就输出：这里是排查用的诊断，静默等于没写。
        // 全部是 stat / 读 maps，开销相对于一次 bindApplication 可以忽略；
        // 只有 getDexFileStatus 要读整个 APK，留在 VERBOSE 后面。
        if (info == null) {
            return;
        }
        try {
            dumpRuntimeGate(info);
            List<String> codePaths = new ArrayList<>();
            if (info.sourceDir != null) {
                codePaths.add(info.sourceDir);
            }
            if (info.splitSourceDirs != null) {
                Collections.addAll(codePaths, info.splitSourceDirs);
            }
            for (String path : codePaths) {
                dumpCodePath(path);
            }
            dumpMapping(codePaths);
            dumpContextRisks(info, guestClassLoader);
        } catch (Throwable ignored) {
            // 诊断代码绝不影响启动
        }
    }

    /**
     * 两道上游闸门。任意一道为真，AOT 编译代码都不会被执行——
     * 这时候「odex 生效」只代表拿到了验证过的 dex，不代表在跑编译代码。
     */
    private static void dumpRuntimeGate(ApplicationInfo info) {
        try {
            boolean javaDebuggable = isJavaDebuggable();
            boolean guestDebuggable =
                    (info.flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
            Log.i(TAG, "gate host-debuggable=" + javaDebuggable
                    + " guest-debuggable=" + guestDebuggable);
            if (javaDebuggable) {
                // ClassLinker::ShouldUseInterpreterEntrypoint: runtime->IsJavaDebuggable() 时
                // 直接 ignore precompiled code 走解释器；而且 OatFileBase::ShouldUnquickenVDex()
                // 也会为真，vdex 会被 unquicken（quickened 指令白拿不到）。
                // 只有宿主自己是非 debuggable 进程（release 包）时才可能跑到 AOT 代码。
                Log.w(TAG, "host process is Java-debuggable: ART ignores AOT code"
                        + " (build a release BlackBox to test real AOT)");
            }
            if (guestDebuggable) {
                // PackageDexOptimizer.getRealCompilerFilter: FLAG_DEBUGGABLE →
                // getSafeModeCompilerFilter → 任何 speed* 都降级成 verify，压根不产出编译代码。
                Log.w(TAG, "guest apk is debuggable: PMS will never compile it above verify");
            }
        } catch (Throwable ignored) {
        }
    }

    private static boolean isJavaDebuggable() {
        try {
            Class<?> vmRuntime = Class.forName("dalvik.system.VMRuntime");
            Object runtime = vmRuntime.getMethod("getRuntime").invoke(null);
            Object value = vmRuntime.getMethod("isJavaDebuggable").invoke(runtime);
            return Boolean.TRUE.equals(value);
        } catch (Throwable ignored) {
            return false;
        }
    }

    private static void dumpCodePath(String path) {
        try {
            File apk = new File(path);
            String base = apk.getName();
            int dot = base.lastIndexOf('.');
            if (dot > 0) {
                base = base.substring(0, dot);
            }
            File oatDir = new File(apk.getParentFile(), "oat/" + ISA);
            // 关键：oat 目录是 0751（owner/group 可读，其他人只能进入），访客进程按宿主 uid
            // 跑，不在 system 组里，所以 readdir 会 EACCES —— 但 stat 单个已知文件名只要
            // 目录可执行就够了。所以这里不能 listFiles()，只能按名字探测。
            Log.i(TAG, "dir " + oatDir.getAbsolutePath()
                    + " readable=" + oatDir.canRead()
                    + " +x=" + oatDir.canExecute());
            String odex = base + ".odex";
            String vdex = base + ".vdex";
            Log.i(TAG, "  " + odex + " len=" + sizeOf(new File(oatDir, odex))
                    + " | " + vdex + " len=" + sizeOf(new File(oatDir, vdex)));
            if (Log.isLoggable(TAG, Log.VERBOSE)) {
                Log.i(TAG, "  status " + path + " -> " + dexFileStatus(path));
            }
        } catch (Throwable e) {
            Log.w(TAG, "probe failed for " + path, e);
        }
    }

    private static long sizeOf(File file) {
        // 不存在返回 -1；存在但读不了内容时 stat 仍然拿得到大小。
        return file.exists() ? file.length() : -1L;
    }

    /**
     * 扫描本进程的内存映射。这是唯一能证明「ART 真的用上了这份产物」的证据：
     * <ul>
     *     <li>base.odex 被映射成 {@code r-xp}：编译代码真的在跑（AOT 生效）；</li>
     *     <li>base.odex 只有 {@code r--p} / base.vdex 被映射：拿到的是 vdex 级内容，
     *         没有编译代码（通常是 verify 过滤器，或 debuggable 进程）；</li>
     *     <li>两者都没有：退回读 APK 内 dex 了。</li>
     * </ul>
     */
    private static void dumpMapping(List<String> codePaths) {
        List<String> wanted = new ArrayList<>();
        for (String path : codePaths) {
            try {
                File apk = new File(path);
                File oatDir = new File(apk.getParentFile(), "oat/" + ISA);
                wanted.add(oatDir.getAbsolutePath() + "/");
            } catch (Throwable ignored) {
            }
        }
        try (BufferedReader reader = new BufferedReader(new FileReader("/proc/self/maps"))) {
            String line;
            int found = 0;
            int execSegments = 0;
            while ((line = reader.readLine()) != null) {
                for (String prefix : wanted) {
                    if (line.contains(prefix)) {
                        if (isExecutableMapping(line)) {
                            execSegments++;
                        }
                        if (found < 8) {
                            Log.i(TAG, "mapped " + line);
                        }
                        found++;
                        break;
                    }
                }
            }
            Log.i(TAG, "oat mappings=" + found + " executable=" + execSegments);
            if (found > 0 && execSegments == 0) {
                Log.w(TAG, "oat is mapped but has no executable segment: vdex-level only");
            }
        } catch (Throwable e) {
            Log.w(TAG, "read /proc/self/maps failed", e);
        }
    }

    /**
     * maps 行格式：{@code addr-addr perms offset dev inode path}，perms 第 3 个字符是 x。
     */
    private static boolean isExecutableMapping(String line) {
        int space = line.indexOf(' ');
        if (space < 0) {
            return false;
        }
        String perms = line.substring(0, space);
        return perms.length() >= 3 && perms.charAt(2) == 'x';
    }

    /**
     * {@code DexFile.getDexFileStatus} 的原始输出，例如
     * {@code [.../oat/arm64/base.odex[status=kOatUpToDate, compilation_filter=speed]]}、
     * {@code [status=kOatContextOutOfDate]}、{@code vdex-only}。
     *
     * <p>注意这个 native 接口不带 class loader context（context_ == nullptr 时 CLC 校验被跳过），
     * 所以它报 up-to-date 不代表运行期一定能用上——以 {@link #dumpMapping} 的映射结果为准。
     */
    private static String dexFileStatus(String path) {
        try {
            Class<?> dexFile = Class.forName("dalvik.system.DexFile");
            Object result = dexFile.getMethod("getDexFileStatus", String.class, String.class)
                    .invoke(null, path, ISA);
            return result == null ? "null" : result.toString();
        } catch (Throwable e) {
            return "unavailable (" + e + ")";
        }
    }

    /**
     * 打印会让 class loader context 对不上、从而拿不到编译代码的两个条件。
     */
    private static void dumpContextRisks(ApplicationInfo info, ClassLoader guestClassLoader) {
        try {
            String[] sharedLibraryFiles = info.sharedLibraryFiles;
            if (sharedLibraryFiles != null) {
                for (String lib : sharedLibraryFiles) {
                    if (lib != null && lib.endsWith(".apk")) {
                        // LoadedApk#makePaths 会把它插到 dex path 最前面，base.apk 不再是第一个
                        // 打开的 dex，运行期 CLC 就比安装期多一节 → 编译代码用不上。
                        Log.w(TAG, "CLC risk: sharedLibraryFiles apk " + lib);
                    }
                }
            }
            if (guestClassLoader != null) {
                ClassLoader parent = guestClassLoader.getParent();
                if (parent != null
                        && !"java.lang.BootClassLoader".equals(parent.getClass().getName())) {
                    // 非 BootClassLoader 的 parent 会在 CLC 里多出一节父链。
                    Log.w(TAG, "CLC risk: guest classloader parent " + parent);
                }
            }
        } catch (Throwable ignored) {
        }
    }

    private static String instructionSetDir() {
        try {
            String abi = Build.SUPPORTED_ABIS != null && Build.SUPPORTED_ABIS.length > 0
                    ? Build.SUPPORTED_ABIS[0]
                    : Build.CPU_ABI;
            if (abi == null) {
                return "arm64";
            }
            if (abi.startsWith("arm64")) {
                return "arm64";
            }
            if (abi.startsWith("armeabi")) {
                return "arm";
            }
            if (abi.startsWith("x86_64")) {
                return "x86_64";
            }
            if (abi.startsWith("x86")) {
                return "x86";
            }
            return abi;
        } catch (Throwable e) {
            return "arm64";
        }
    }
}
