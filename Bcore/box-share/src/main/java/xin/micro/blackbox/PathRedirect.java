package xin.micro.blackbox;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;

/**
 * 纯 Java 版的路径重定向（迁移自 native box::io）。
 *
 * 与原 native 实现的语义保持一致：
 *  - 配置写入用 synchronized 串行化，读方用不可变快照 + AtomicReference 发布；
 *  - 已经在虚拟根之下 / 属于宿主包私有目录 / 真实 APK 等路径不重定向；
 *  - /data/user/<uid>/...、/data/user_de/<uid>/... 保留调用者指定的 uid；
 *  - /data/data/... 映射到当前虚拟 uid；
 *  - 外部存储别名（/sdcard 等）归一到 ex_v/storage/emulated/<uid>。
 *
 * 注意：Java 侧无法在 vfork 子进程等极端环境下保证与 native 相同的“无锁无分配”
 * 特性，但快照读本身是原子的，且不会持锁做字符串操作。
 */
public final class PathRedirect {

    private PathRedirect() {
    }

    private static final String VIRTUAL_MARKER = "/xin.micro.blackboxa64/virtual";
    private static final String VIRTUAL_MARKER2 = "/xin.micro.blackboxa64/files/virtual";

    private static final String[] USER_ROOTS = {"/data/user/", "/data/user_de/"};
    private static final String[] EXTERNAL_ALIASES = {
            "/sdcard",
            "/mnt/sdcard",
            "/storage/self/primary",
            "/storage/emulated/legacy",
    };

    // ---------------- 配置与快照 ----------------

    private static final Object CONFIG_LOCK = new Object();

    private static volatile int userId = 0;
    // 本进程所属的虚拟进程槽位号。与 native box::io 的 RedirectSnapshot.vpid 同构：
    // 它不参与路径映射，只是随 clientconfig 一起下发的配置元数据（native 侧用它给
    // exec 出的子进程写 BOX_VPID）。按 DEVELOPER.md 的要求与 redirect.cpp 同步。
    private static volatile int vpid = -1;
    private static volatile String internalPrefix = "";
    private static volatile String externalPrefix = "";
    private static volatile String hostPackage = "";

    /** 不可变快照：set* 时整体重建并原子发布，读方只做一次 get。 */
    private static final AtomicReference<Snapshot> SNAPSHOT =
            new AtomicReference<>(new Snapshot(0, -1, "", "", ""));

    private static final class Snapshot {
        final int userId;
        final int vpid;
        final String internalPrefix;   // 已去掉尾部 '/'
        final String externalPrefix;   // 已去掉尾部 '/'
        final String hostPackage;

        Snapshot(int userId, int vpid, String internalPrefix, String externalPrefix,
                 String hostPackage) {
            this.userId = Math.max(userId, 0);
            this.vpid = vpid;
            this.internalPrefix = trimTrailingSlashes(internalPrefix);
            this.externalPrefix = trimTrailingSlashes(externalPrefix);
            this.hostPackage = hostPackage == null ? "" : hostPackage;
        }
    }

    private static Snapshot snapshot() {
        return SNAPSHOT.get();
    }

    private static void publishSnapshotLocked() {
        SNAPSHOT.set(new Snapshot(userId, vpid, internalPrefix, externalPrefix,
                                  hostPackage));
    }

    /** 单独设置 vpid（clientconfig 到手后由 BClient.initProcess 调用）。 */
    public static void setVpid(int vpid) {
        synchronized (CONFIG_LOCK) {
            PathRedirect.vpid = vpid;
            publishSnapshotLocked();
        }
    }

    /** 当前 vpid；-1 表示还不知道。 */
    public static int vpid() {
        return snapshot().vpid;
    }

    /** 一次性配置全部参数。 */
    public static void configure(int userId,
                                 @Nullable String internalPrefix,
                                 @Nullable String externalPrefix,
                                 @Nullable String hostPackage) {
        synchronized (CONFIG_LOCK) {
            PathRedirect.userId = Math.max(userId, 0);
            if (internalPrefix != null) {
                PathRedirect.internalPrefix = internalPrefix;
            }
            if (externalPrefix != null) {
                PathRedirect.externalPrefix = externalPrefix;
            }
            if (hostPackage != null) {
                PathRedirect.hostPackage = hostPackage;
            }
            publishSnapshotLocked();
        }
    }

    // ---------------- 对外映射 API ----------------

    /**
     * 纯查询：把真实路径映射成虚拟路径。
     *
     * @return 映射后的路径；null 表示不需要/不能重定向。
     */
    @Nullable
    public static String mapPath(@Nullable String path) {
        return mapPath(path, snapshot());
    }

    @Nullable
    private static String mapPath(@Nullable String path, Snapshot config) {
        if (path == null || path.isEmpty() || path.charAt(0) != '/') {
            return null;
        }
        if (path.contains(VIRTUAL_MARKER) || path.contains(VIRTUAL_MARKER2)) {
            return null;
        }

        final String inV = config.internalPrefix;
        final String exV = config.externalPrefix;

        if (isUnderRoot(path, inV) || isUnderRoot(path, exV)) {
            return null;
        }

        if (!config.hostPackage.isEmpty()
                && config.hostPackage.equals(dataPathPackage(path))) {
            return null;
        }

        String mapped = mapDataUserPath(path, "/data/user/", inV);
        if (mapped != null) {
            return mapped;
        }
        mapped = mapDataUserPath(path, "/data/user_de/", inV);
        if (mapped != null) {
            return mapped;
        }

        if (("/data/user".equals(path) || "/data/user_de".equals(path)) && !inV.isEmpty()) {
            return inV + path;
        }

        if (hasPathPrefix(path, "/data/data")) {
            if (inV.isEmpty()) {
                return null;
            }
            return inV + "/data/user/" + config.userId + pathSuffix(path, "/data/data");
        }

        if (path.startsWith("/data/app/~~") && (isRealApkName(path) || isRealOatPath(path))) {
            return null;
        }

        if (hasPathPrefix(path, "/data/app")) {
            if (inV.isEmpty()) {
                return null;
            }
            return inV + "/data/app" + pathSuffix(path, "/data/app");
        }

        if (hasPathPrefix(path, "/data/misc")) {
            if (inV.isEmpty()) {
                return null;
            }
            return inV + "/data/misc" + pathSuffix(path, "/data/misc");
        }

        // 外部存储别名：/sdcard、/mnt/sdcard 等
        if (!exV.isEmpty()) {
            for (String alias : EXTERNAL_ALIASES) {
                if (hasPathPrefix(path, alias)) {
                    return exV + "/storage/emulated/" + config.userId + pathSuffix(path, alias);
                }
            }
        }

        if ("/storage/emulated".equals(path) && !exV.isEmpty()) {
            return exV + "/storage/emulated";
        }

        if (path.startsWith("/storage/emulated/")) {
            if (exV.isEmpty()) {
                return null;
            }
            final String tail = path.substring("/storage/emulated/".length());
            final int slash = tail.indexOf('/');
            final String user = slash < 0 ? tail : tail.substring(0, slash);
            if (isDigits(user)) {
                final String suffix = slash < 0 ? "" : tail.substring(slash);
                return exV + "/storage/emulated/" + user + suffix;
            }
            return null;
        }

        return null;
    }

    /**
     * 对路径做重定向，返回可直接使用的路径（对应 native 的 apply_redirect）。
     * 相对路径会先基于当前 cwd 解析成绝对路径再映射。
     *
     * @return 重定向后的路径；绝对路径未命中时原样返回 path，
     *         相对路径则返回基于 cwd 解析后的绝对路径。
     */
    @NonNull
    public static String apply(@Nullable String path) {
        if (path == null || path.isEmpty()) {
            return path == null ? "" : path;
        }

        String lookup = path;
        if (path.charAt(0) != '/') {
            final String absolute = resolveAtPath(path);
            if (absolute == null) {
                return path;
            }
            lookup = absolute;
        }

        final String mapped = mapPath(lookup);
        if (mapped == null) {
            if (path.charAt(0) == '/') {
                return path;
            }
            final String normalizedLookup = normalizePath(lookup);
            return normalizedLookup.isEmpty() ? path : normalizedLookup;
        }

        final String normalized = normalizePath(mapped);
        if (normalized.isEmpty() || normalized.equals(path)) {
            return path;
        }
        return normalized;
    }

    /** 与 apply 相同，但 path 为 null 时安全返回 null。 */
    @Nullable
    public static String applyOrNull(@Nullable String path) {
        return path == null ? null : apply(path);
    }

    /**
     * 反向还原：把虚拟路径还原成真实路径（去掉虚拟根前缀，对应 native 的 reverse_redirect）。
     *
     * @return 还原后的路径；原样返回 path 表示不在虚拟根之下。
     */
    @NonNull
    public static String reverse(@Nullable String path) {
        if (path == null || path.isEmpty()) {
            return path == null ? "" : path;
        }
        final Snapshot config = snapshot();
        for (String root : new String[]{config.internalPrefix, config.externalPrefix}) {
            if (root.isEmpty() || "/".equals(root)) {
                continue;
            }
            if (path.startsWith(root)
                    && (path.length() == root.length()
                        || path.charAt(root.length()) == '/')) {
                return path.length() == root.length() ? "/" : path.substring(root.length());
            }
        }
        return path;
    }

    /** 与 reverse 相同，但 path 为 null 时安全返回 null。 */
    @Nullable
    public static String reverseOrNull(@Nullable String path) {
        return path == null ? null : reverse(path);
    }

    /** path 是否位于内部/外部虚拟根之下（对应 native 的 is_virtual_path）。 */
    public static boolean isVirtualPath(@Nullable String path) {
        if (path == null || path.isEmpty() || path.charAt(0) != '/') {
            return false;
        }
        final Snapshot config = snapshot();
        for (String root : new String[]{config.internalPrefix, config.externalPrefix}) {
            if (root.isEmpty() || "/".equals(root)) {
                continue;
            }
            if (hasPathPrefix(path, root)) {
                return true;
            }
        }
        return false;
    }

    /** 批量版本，整批只读取一次快照；结果与逐个调用 mapPath 一致。 */
    @NonNull
    public static String[] mapPaths(@NonNull String[] paths) {
        final Snapshot config = snapshot();
        final String[] result = new String[paths.length];
        for (int i = 0; i < paths.length; i++) {
            result[i] = mapPath(paths[i], config);
        }
        return result;
    }

    // ---------------- 内部工具 ----------------

    private static String trimTrailingSlashes(String root) {
        if (root == null) {
            return "";
        }
        int end = root.length();
        while (end > 1 && root.charAt(end - 1) == '/') {
            end--;
        }
        return root.substring(0, end);
    }

    private static boolean isDigits(String value) {
        if (value == null || value.isEmpty()) {
            return false;
        }
        for (int i = 0; i < value.length(); i++) {
            final char ch = value.charAt(i);
            if (ch < '0' || ch > '9') {
                return false;
            }
        }
        return true;
    }

    /** path 是否位于 root 之下的子路径（root 自身不算）。 */
    private static boolean isUnderRoot(String path, String root) {
        return !root.isEmpty() && path.length() > root.length()
                && path.startsWith(root) && path.charAt(root.length()) == '/';
    }

    /** path 是否等于 prefix 或位于 prefix 之下（边界必须是 '/'）。 */
    private static boolean hasPathPrefix(String path, String prefix) {
        if (prefix.isEmpty() || path.length() < prefix.length()) {
            return false;
        }
        if (!path.startsWith(prefix)) {
            return false;
        }
        return path.length() == prefix.length() || path.charAt(prefix.length()) == '/';
    }

    /** prefix 之后的部分（含前导 '/'；正好等于 prefix 时为空串）。 */
    private static String pathSuffix(String path, String prefix) {
        return path.length() == prefix.length() ? "" : path.substring(prefix.length());
    }

    /** /data/user/<uid>/... 与 /data/user_de/<uid>/...：保留调用者指定的 uid。 */
    @Nullable
    private static String mapDataUserPath(String raw, String prefix, String inV) {
        if (inV.isEmpty() || !raw.startsWith(prefix)) {
            return null;
        }
        final String tail = raw.substring(prefix.length());
        final int slash = tail.indexOf('/');
        final String user = slash < 0 ? tail : tail.substring(0, slash);
        if (!isDigits(user)) {
            return null;
        }
        final String suffix = slash < 0 ? "" : tail.substring(slash);
        return inV + prefix + user + suffix;
    }

    /**
     * 提取私有数据路径中的包名：
     *   /data/data/<pkg>/...            -> <pkg>
     *   /data/user/<uid>/<pkg>/...      -> <pkg>
     *   /data/user_de/<uid>/<pkg>/...   -> <pkg>
     * 不匹配时返回空串。
     */
    @NonNull
    private static String dataPathPackage(String path) {
        final String kDataData = "/data/data/";
        if (path.startsWith(kDataData)) {
            final int start = kDataData.length();
            final int slash = path.indexOf('/', start);
            return slash < 0 ? path.substring(start) : path.substring(start, slash);
        }

        for (String root : USER_ROOTS) {
            if (!path.startsWith(root)) {
                continue;
            }
            final int userStart = root.length();
            final int userSlash = path.indexOf('/', userStart);
            if (userSlash < 0) {
                return "";
            }
            final String user = path.substring(userStart, userSlash);
            if (!isDigits(user)) {
                return "";
            }
            final int packageStart = userSlash + 1;
            final int packageSlash = path.indexOf('/', packageStart);
            return packageSlash < 0
                    ? path.substring(packageStart)
                    : path.substring(packageStart, packageSlash);
        }
        return "";
    }

    /** /data/app/~~** 下必须按真实路径打开的安装包：base.apk 与 split_*.apk。 */
    private static boolean isRealApkName(String path) {
        final int slash = path.lastIndexOf('/');
        if (slash < 0) {
            return false;
        }
        final String name = path.substring(slash + 1);
        if ("base.apk".equals(name)) {
            return true;
        }
        return name.length() > 10
                && name.startsWith("split_")
                && name.endsWith(".apk");
    }

    /**
     * /data/app/~~** 下的 oat 产物目录，必须按真实路径打开。
     *
     * <p>ART 从 APK 的 dex_location 推 derived oat/vdex 位置（{@code OatFileAssistant::
     * DexLocationToOdexFilename}）：{@code <apk目录>/oat/<isa>/<base>.odex}，vdex 同目录同名。
     * 系统在安装时就已经为每个应用做过校验/编译，产物就在 {@code /data/app/~~xxx/oat/} 下。
     * 这些路径一旦被映射进虚拟树，ART 只会拿到 ENOENT，于是退回直接读 APK 里的 dex：
     * 丢掉「已验证 + quickened」的 vdex，也丢掉编译好的机器码，每次冷启动都要重新解释执行。
     *
     * <p>放行后 {@code OatFileManager::OpenDexFilesFromOat} 能正常打开它们：CLC 匹配时吃到
     * 编译代码；不匹配时 {@code GetBestInfo} 自动回落到同目录的 vdex-only（无需编译代码，
     * 但省掉 verify 和 APK 解压）。两边都不成立时 ART 仍按原路退化为读 APK，无副作用。
     *
     * <p>只放行 {@code <hash>/<包名>-<后缀>/oat} 这一层目录（及其下所有内容），
     * 避免路径里别处碰巧出现 "/oat" 的无关文件也被放行。
     */
    private static boolean isRealOatPath(String path) {
        // 结构：/data/app/~~<hash>/<包名>-<后缀>/oat/<isa>/<base>.odex|.vdex
        // 只有「oat」这一层目录及其下内容需要放行；路径里别处出现的 "/oat" 不算。
        final String prefix = "/data/app/~~";
        if (!path.startsWith(prefix)) {
            return false;
        }
        int cursor = prefix.length();
        // 第 1 段：hash（~~ 后到下一个 '/'）
        cursor = path.indexOf('/', cursor);
        if (cursor < 0) {
            return false;
        }
        // 第 2 段：<包名>-<后缀>
        cursor = path.indexOf('/', cursor + 1);
        if (cursor < 0) {
            return false;
        }
        // 第 3 段必须正好是 "oat"
        return hasPathPrefix(path.substring(cursor), "/oat");
    }

    /**
     * 相对路径解析成绝对路径（对应 native 的 resolve_at_path(AT_FDCWD, ...)）。
     * 如果 cwd 本身是虚拟路径，先 reverse 回真实路径，保证拼接后能被 mapPath 命中。
     */
    @Nullable
    private static String resolveAtPath(String path) {
        String cwd;
        try {
            cwd = System.getProperty("user.dir");
        } catch (Throwable t) {
            cwd = null;
        }
        if (cwd == null || cwd.isEmpty() || cwd.charAt(0) != '/') {
            return null;
        }
        final String guestCwd = reverse(cwd);
        final String base = guestCwd.isEmpty() ? "/" : guestCwd;
        if (base.endsWith("/")) {
            return base + path;
        }
        return base + "/" + path;
    }

    /**
     * 路径归一化：折叠重复 '/'、去掉 "."、按内核语义消解 ".."。
     * 与 native 的 normalize_in_place 行为一致。
     */
    @NonNull
    public static String normalizePath(@Nullable String path) {
        if (path == null || path.isEmpty()) {
            return "";
        }
        final boolean absolute = path.charAt(0) == '/';
        final List<String> segments = new ArrayList<>();
        int index = 0;
        final int length = path.length();
        while (index < length) {
            // 跳过连续 '/'
            while (index < length && path.charAt(index) == '/') {
                index++;
            }
            final int start = index;
            while (index < length && path.charAt(index) != '/') {
                index++;
            }
            if (start == index) {
                continue;
            }
            final String segment = path.substring(start, index);
            if (".".equals(segment)) {
                continue;
            }
            if ("..".equals(segment)) {
                if (!segments.isEmpty()) {
                    segments.remove(segments.size() - 1);
                }
                continue;
            }
            segments.add(segment);
        }

        if (segments.isEmpty()) {
            return absolute ? "/" : "";
        }
        final StringBuilder builder = new StringBuilder(path.length());
        if (absolute) {
            builder.append('/');
        }
        for (int i = 0; i < segments.size(); i++) {
            if (i > 0) {
                builder.append('/');
            }
            builder.append(segments.get(i));
        }
        return builder.toString();
    }
}