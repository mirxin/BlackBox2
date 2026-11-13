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
 * ART 于是会去找同目录下的 {@code oat/<isa>/base.odex|.vdex}。这些文件以前被路径重定向
 * 映射进了虚拟树（打不开），访客只能解释执行；现在 {@code PathRedirect} 与
 * {@code redirect_map.cpp} 放行了 {@code /data/app/~~<hash>/<包名>-<后缀>/oat}，这里把
 * 实际命中情况打出来。
 *
 * <p>三级收益从高到低：
 * <ol>
 *     <li>odex 的编译代码被映射（{@code /proc/self/maps} 里有可执行的 oat 段）；</li>
 *     <li>vdex-only（无编译代码，但带已验证的 class status + quickened 指令）；</li>
 *     <li>读 APK 内 dex（解释执行，也就是本次改动前的状态）。</li>
 * </ol>
 *
 * <p>只做日志，任何异常都吞掉，绝不参与启动流程。
 */
public final class GuestOatProbe {

    private static final String TAG = "GuestOatProbe";

    /** oat 目录名用的指令集：arm64 / arm / x86 / x86_64。 */
    private static final String ISA = instructionSetDir();

    private GuestOatProbe() {
    }

    public static void dump(ApplicationInfo info, ClassLoader guestClassLoader) {
        // 便宜的部分（列目录、扫 maps）默认就开着，否则排查时什么都看不到；
        // 贵的部分（getDexFileStatus 要读整个 APK 算校验和、逐个文件打 size）压在 VERBOSE 后面：
        //   adb shell setprop log.tag.GuestOatProbe VERBOSE   （进程需重启）
        if (info == null || !Log.isLoggable(TAG, Log.INFO)) {
            return;
        }
        try {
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

    private static void dumpCodePath(String path) {
        try {
            File apk = new File(path);
            File oatDir = new File(apk.getParentFile(), "oat/" + ISA);
            // 注意：这个 listFiles 走的是 libc 的 open/getdents，会被路径重定向改写，
            // 所以它看到的是「访客视角」——也就是 ART 实际能打开的那个目录。
            Log.i(TAG, "guest " + describe(oatDir));
            // /proc/self/root 前缀不匹配任何重定向规则，能拿到磁盘上的真实情况。
            // 两者不一致说明 native 侧的放行没生效（或没重新编译 so）。
            Log.i(TAG, "real  " + describe(new File("/proc/self/root" + oatDir.getAbsolutePath())));
            if (Log.isLoggable(TAG, Log.VERBOSE)) {
                File[] files = oatDir.listFiles();
                if (files != null) {
                    for (File file : files) {
                        Log.i(TAG, "  " + file.getName() + " size=" + file.length());
                    }
                }
                Log.i(TAG, "status " + path + " -> " + dexFileStatus(path));
            }
        } catch (Throwable e) {
            Log.w(TAG, "probe failed for " + path, e);
        }
    }

    private static String describe(File dir) {
        File[] files = dir.listFiles();
        if (files == null) {
            return dir + " entries=-1 (打不开)";
        }
        StringBuilder builder = new StringBuilder(dir.toString())
                .append(" entries=").append(files.length);
        for (File file : files) {
            builder.append(' ').append(file.getName());
        }
        return builder.toString();
    }

    /**
     * 扫描本进程的内存映射。这是唯一能证明「ART 真的用上了这份产物」的证据：
     * base.odex 若被以 r-xp 映射，说明编译代码在跑；只映射了 base.vdex 说明是 vdex-only；
     * 两者都没有就是退回读 APK 内 dex 了。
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
            while ((line = reader.readLine()) != null) {
                for (String prefix : wanted) {
                    if (line.contains(prefix)) {
                        if (found < 8) {
                            Log.i(TAG, "mapped " + line);
                        }
                        found++;
                        break;
                    }
                }
            }
            Log.i(TAG, "oat mappings=" + found);
        } catch (Throwable e) {
            Log.w(TAG, "read /proc/self/maps failed", e);
        }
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

    /** 打印会让 class loader context 对不上、从而拿不到编译代码的两个条件。 */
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
