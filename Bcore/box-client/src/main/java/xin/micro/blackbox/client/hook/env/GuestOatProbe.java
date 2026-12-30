/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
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

/** 诊断（仅日志）：探测访客 oat/vdex 是否被 ART 用上。oat 目录放行已回退（OatFile* cookie 会让旧 native 校验崩）。 */
public final class GuestOatProbe {
    private static final String TAG = "GuestOatProbe";

    private static final String ISA = instructionSetDir();

    private GuestOatProbe() {
    }

    // 默认输出；全部 stat / 读 maps，getDexFileStatus 读整个 APK 留在 VERBOSE。
    public static void dump(ApplicationInfo info, ClassLoader guestClassLoader) {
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
            // 诊断绝不影响启动。
        }
    }

    // debuggable 宿主/访客都会让 ART 忽略或降级 AOT。
    private static void dumpRuntimeGate(ApplicationInfo info) {
        try {
            boolean javaDebuggable = isJavaDebuggable();
            boolean guestDebuggable =
                    (info.flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
            Log.i(TAG, "gate host-debuggable=" + javaDebuggable
                    + " guest-debuggable=" + guestDebuggable);
            if (javaDebuggable) {
                Log.w(TAG, "host process is Java-debuggable: ART ignores AOT code"
                        + " (build a release BlackBox to test real AOT)");
            }
            if (guestDebuggable) {
                Log.w(TAG, "guest apk is debuggable: PMS will never compile it above verify");
            }
        } catch (Throwable ignored) {
            // Diagnostics must never affect guest startup.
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
            // oat 目录 0751 不可 readdir，只能按已知文件名 stat。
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
        return file.exists() ? file.length() : -1L;
    }

    // /proc/self/maps 里 r-xp 段证明 AOT 生效；仅映射无 x 为 vdex 级。
    private static void dumpMapping(List<String> codePaths) {
        List<String> wanted = new ArrayList<>();
        for (String path : codePaths) {
            try {
                File apk = new File(path);
                File oatDir = new File(apk.getParentFile(), "oat/" + ISA);
                wanted.add(oatDir.getAbsolutePath() + "/");
            } catch (Throwable ignored) {
                // Skip malformed code path.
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

    // maps 行：addr-addr perms offset dev inode path，perms 第 3 字符为 x。
    private static boolean isExecutableMapping(String line) {
        int space = line.indexOf(' ');
        if (space < 0) {
            return false;
        }
        String perms = line.substring(0, space);
        return perms.length() >= 3 && perms.charAt(2) == 'x';
    }

    // 该 native 接口不带 class loader context，结果仅供参照；以 dumpMapping 为准。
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

    private static void dumpContextRisks(ApplicationInfo info, ClassLoader guestClassLoader) {
        try {
            String[] sharedLibraryFiles = info.sharedLibraryFiles;
            if (sharedLibraryFiles != null) {
                for (String lib : sharedLibraryFiles) {
                    if (lib != null && lib.endsWith(".apk")) {
                        // 会插到 dex path 最前面，运行期 CLC 比安装期多一节。
                        Log.w(TAG, "CLC risk: sharedLibraryFiles apk " + lib);
                    }
                }
            }
            if (guestClassLoader != null) {
                ClassLoader parent = guestClassLoader.getParent();
                if (parent != null
                        && !"java.lang.BootClassLoader".equals(parent.getClass().getName())) {
                    // 非 BootClassLoader parent 会在 CLC 里多出一节父链。
                    Log.w(TAG, "CLC risk: guest classloader parent " + parent);
                }
            }
        } catch (Throwable ignored) {
            // Diagnostics must never affect guest startup.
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
