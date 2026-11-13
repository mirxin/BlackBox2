package com.blackbox.plugin.xposed.manage;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.Charset;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

import com.blackbox.plugin.xposed.manage.XposedModuleEntry.State;

/**
 * 只读地检查一个 APK「是不是合法 Xposed 模块」，并读出可供界面展示的元数据。
 *
 * <p>判据只有一条：{@code assets/xposed_init} 存在且至少有一行非注释的类名。
 * 这正是运行期装载层的判据（{@code XposedModuleLoader} 读同一个文件），
 * 所以「导入时通过 = 启动时能被打上」。</p>
 *
 * <p>同时读三个<b>辅助</b>信息（缺失不算错，只影响展示与排错）：</p>
 * <ul>
 *   <li>{@code assets/xposed_init} 的入口类名列表；</li>
 *   <li>APK 里 {@code lib/arm64-v8a} 的 .so 名单（模块带 native 时用于确认架构匹配）；</li>
 *   <li>APK 的 {@code classes.dex} 是否存在（缺 dex 时模块必然加载失败）。</li>
 * </ul>
 *
 * <p>刻意<b>不</b>校验类是否存在：那需要 DexClassLoader + 实例化，导入阶段做太重，
 * 而且模块的父类可能依赖宿主版本。类名写错的话运行期日志会明确报
 * {@code unable to instantiate entry}。</p>
 */
public final class XposedModuleInspector {

    private static final String INIT_ENTRY = "assets/xposed_init";
    private static final String INIT_ENTRY_ALT = "assets/xposed_init.txt";
    private static final String CLASSES_DEX = "classes.dex";
    private static final String ABI_DIR = "lib/arm64-v8a/";
    private static final int MAX_INIT_BYTES = 64 * 1024;

    private XposedModuleInspector() {
    }

    /** 检查结果：入口类名列表、native 库、dex 是否存在、失败原因。 */
    public static final class Result {
        private final List<String> entries;
        private final List<String> nativeLibraries;
        private final boolean hasClassesDex;
        private final String error;

        Result(List<String> entries, List<String> nativeLibraries,
               boolean hasClassesDex, String error) {
            this.entries = entries;
            this.nativeLibraries = nativeLibraries;
            this.hasClassesDex = hasClassesDex;
            this.error = error;
        }

        /** 是否合法（能读出至少一个入口）。 */
        public boolean isValid() {
            return error == null && !entries.isEmpty();
        }

        public List<String> getEntries() {
            return entries;
        }

        public List<String> getNativeLibraries() {
            return nativeLibraries;
        }

        /** APK 里有没有 {@code classes.dex}。没有的话模块一定加载不起来。 */
        public boolean hasClassesDex() {
            return hasClassesDex;
        }

        /** 不合法时的原因（合法时为 null）。 */
        public String getError() {
            return error;
        }
    }

    /**
     * 检查 APK。
     *
     * @param apk 待检查文件；为 null 或不存在时返回失败结果而不是抛异常
     */
    public static Result inspect(File apk) {
        List<String> entries = new ArrayList<>();
        List<String> nativeLibraries = new ArrayList<>();
        boolean hasClassesDex = false;
        if (apk == null || !apk.isFile()) {
            return new Result(entries, nativeLibraries, false, "文件不存在");
        }
        try (ZipFile zipFile = new ZipFile(apk)) {
            // 先扫一遍全表：dex 与 so 都在同一个 pass 里拿到，避免反复开 zip
            java.util.Enumeration<? extends ZipEntry> all = zipFile.entries();
            while (all.hasMoreElements()) {
                ZipEntry candidate = all.nextElement();
                if (candidate.isDirectory()) {
                    continue;
                }
                String name = candidate.getName();
                if (CLASSES_DEX.equals(name)) {
                    hasClassesDex = true;
                } else if (name.startsWith(ABI_DIR) && name.endsWith(".so")) {
                    String fileName = name.substring(ABI_DIR.length());
                    if (!fileName.isEmpty() && fileName.indexOf('/') < 0) {
                        nativeLibraries.add(fileName);
                    }
                }
            }

            ZipEntry entry = zipFile.getEntry(INIT_ENTRY);
            if (entry == null) {
                entry = zipFile.getEntry(INIT_ENTRY_ALT);
            }
            if (entry == null || entry.isDirectory()) {
                return new Result(entries, nativeLibraries, hasClassesDex,
                        "不是 Xposed 模块：缺少 " + INIT_ENTRY);
            }
            byte[] content = readEntry(zipFile, entry);
            for (String line : new String(content, Charset.forName("UTF-8")).split("\\r?\\n")) {
                String name = line.trim();
                if (name.isEmpty() || name.startsWith("#")) {
                    continue;
                }
                if (!entries.contains(name)) {
                    entries.add(name);
                }
            }
            if (entries.isEmpty()) {
                return new Result(entries, nativeLibraries, hasClassesDex,
                        INIT_ENTRY + " 里没有任何入口类名");
            }
            if (!hasClassesDex) {
                // 没有 dex 但有 xposed_init：能识别成模块，但实例化入口必然失败。
                // 不直接判无效（有些模块把代码放在别的 dex 名里），只把信息带出去。
                return new Result(entries, nativeLibraries, false,
                        "缺少 classes.dex，入口类无法加载");
            }
            return new Result(entries, nativeLibraries, hasClassesDex, null);
        } catch (IOException e) {
            return new Result(entries, nativeLibraries, hasClassesDex,
                    "无法读取 APK：" + e.getMessage());
        }
    }

    /** 供列表展示：把检查结果映射成 {@link State}。 */
    public static State stateOf(Result result) {
        return result != null && result.isValid() ? State.OK : State.INVALID;
    }

    private static byte[] readEntry(ZipFile zipFile, ZipEntry entry) throws IOException {
        try (InputStream input = zipFile.getInputStream(entry)) {
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            int total = 0;
            int read;
            while ((read = input.read(buffer)) != -1) {
                total += read;
                if (total > MAX_INIT_BYTES) {
                    throw new IOException(entry.getName() + " 超过 " + MAX_INIT_BYTES + " 字节");
                }
                output.write(buffer, 0, read);
            }
            return output.toByteArray();
        }
    }
}
