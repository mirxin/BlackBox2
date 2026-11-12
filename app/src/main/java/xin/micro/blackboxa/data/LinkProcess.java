package xin.micro.blackboxa.data;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

/**
 * 一个已注册到 native link 的进程。
 *
 * <p>字段与 native 侧 {@code link_service.cpp} 拼串的顺序严格一致：
 * {@code "pid,vpid,parentVpid,vuid,userId,packageName,processName"}。所有被
 * {@code libvmpreload.so} 注入的进程（有 ART 的访客进程、exec 出来的 {@code sh}、
 * fork 出来的子进程）都走同一条 socket 通道注册上来，因此这里不区分来源。
 */
public final class LinkProcess {

    public final int pid;
    public final int vpid;
    /** 父进程的 vpid；-1 表示这是虚拟应用的主进程。 */
    public final int parentVpid;
    public final int vuid;
    public final int userId;
    /** 可能是空串：exec 出来的 native 子进程只有祖先链归属，未必知道包名。 */
    public final String packageName;
    /** 可能是空串，同上。 */
    public final String processName;

    private LinkProcess(int pid, int vpid, int parentVpid, int vuid, int userId,
                        String packageName, String processName) {
        this.pid = pid;
        this.vpid = vpid;
        this.parentVpid = parentVpid;
        this.vuid = vuid;
        this.userId = userId;
        this.packageName = packageName;
        this.processName = processName;
    }

    /**
     * 解析一行快照。字段不足或 pid 非法时返回 null（宁可少一行，也不要在列表里
     * 放一条点不动的僵尸项）。
     */
    @Nullable
    public static LinkProcess parse(@Nullable String row) {
        if (row == null) {
            return null;
        }
        // 包名与进程名里不会有逗号，所以按逗号切分是安全的；但进程名可能为空，
        // 因此不能要求 split 出 7 段。
        String[] parts = row.split(",", 7);
        if (parts.length < 7) {
            return null;
        }
        int pid;
        int vpid;
        int parentVpid;
        int vuid;
        int userId;
        try {
            pid = Integer.parseInt(parts[0].trim());
            vpid = Integer.parseInt(parts[1].trim());
            parentVpid = Integer.parseInt(parts[2].trim());
            vuid = Integer.parseInt(parts[3].trim());
            userId = Integer.parseInt(parts[4].trim());
        } catch (NumberFormatException e) {
            return null;
        }
        if (pid <= 0) {
            return null;
        }
        return new LinkProcess(pid, vpid, parentVpid, vuid, userId, parts[5], parts[6]);
    }

    /** 列表主标题：优先进程名，其次包名，最后退回 pid。 */
    @NonNull
    public String displayName() {
        if (processName != null && !processName.isEmpty()) {
            return processName;
        }
        if (packageName != null && !packageName.isEmpty()) {
            return packageName;
        }
        return "pid " + pid;
    }

    /** 副标题：包名 + 各类 id，方便排查哪个进程没退干净。 */
    @NonNull
    public String detail() {
        StringBuilder builder = new StringBuilder();
        if (packageName != null && !packageName.isEmpty()) {
            builder.append(packageName);
        }
        append(builder, "pid", pid);
        append(builder, "vpid", vpid);
        if (parentVpid >= 0) {
            append(builder, "parent", parentVpid);
        }
        append(builder, "vuid", vuid);
        append(builder, "user", userId);
        return builder.toString();
    }

    private static void append(StringBuilder builder, String key, int value) {
        if (value <= 0) {
            return;
        }
        if (builder.length() > 0) {
            builder.append("  ");
        }
        builder.append(key).append('=').append(value);
    }
}
