package xin.micro.blackbox.client.managers;

import android.os.RemoteException;
import android.util.Log;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

import xin.micro.blackbox.server.link.ILinkManager;
import xin.micro.blackbox.share.ServicesNames;

/**
 * native link 注册表的客户端门面。
 *
 * <p>注册表在 {@code :black} 进程的 native（{@code link_service.cpp}）里，其它进程既没有
 * native 句柄也不该直接加载 {@code libbmlink.so}；服务端把它包成了
 * {@link ILinkManager}（实现类 {@code xin.micro.blackbox.server.BLinkManagerService}，
 * 注册名 {@link ServicesNames#LINK_MANAGER}），这里照其它 {@code BXxxManager} 的样子
 * 通过 {@link ServicesMain} 拿代理。</p>
 *
 * <p>用途：在客户端/宿主进程里查看已注册的 native 进程、要求它们自杀、下发运行期隐藏
 * so 名单，以及反向调用子进程里注册的 native 函数。所有方法都是「尽力而为」——
 * link 不可用（服务端还没起来、设备不支持、没人跑过虚拟应用）时返回空数组 / 0 /
 * {@code null}，不抛异常，调用方不需要额外判断平台。</p>
 *
 * <p>注意：{@link #getClients()} 返回的每一行格式为
 * {@code "pid,vpid,parentVpid,vuid,userId,packageName,processName"}，字段位置见
 * {@link #FIELD_PID} 等常量；需要结构化数据时用 {@link #getClientList()}。</p>
 */
public class BLinkManager extends BlackManager<ILinkManager> {

    public static final String TAG = "BLinkManager";

    /**
     * {@link #getClients()} 每行里各字段的下标，与服务端
     * {@code BLinkManagerService.FIELD_*} 以及 native 侧拼串顺序一致。
     *
     * <p>不直接引用服务端常量：{@code box-client} 不能依赖 {@code Bcore}（依赖方向是
     * 反的），改动其中一边时必须同步另一边。</p>
     */
    public static final int FIELD_PID = 0;
    public static final int FIELD_VPID = 1;
    public static final int FIELD_PARENT_VPID = 2;
    public static final int FIELD_VUID = 3;
    public static final int FIELD_USER_ID = 4;
    public static final int FIELD_PACKAGE_NAME = 5;
    public static final int FIELD_PROCESS_NAME = 6;

    /**
     * 一行快照的字段数。
     */
    public static final int FIELD_COUNT = 7;

    private static final BLinkManager instance = new BLinkManager();

    private BLinkManager() {
    }

    public static BLinkManager get() {
        return instance;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.LINK_MANAGER;
    }

    /**
     * link 服务是否可用（服务端进程在、且已经发布 LINK_MANAGER）。
     */
    public boolean isReady() {
        return getService() != null;
    }

    /**
     * 已注册进程的快照，每行见类注释。
     *
     * @return 不可用时返回空数组，绝不返回 {@code null}
     */
    @NonNull
    public String[] getClients() {
        ILinkManager service = getService();
        if (service == null) {
            return new String[0];
        }
        try {
            String[] rows = service.getClients();
            return rows != null ? rows : new String[0];
        } catch (RemoteException e) {
            onRemoteException(e);
        } catch (RuntimeException e) {
            onRemoteException(e);
        }
        return new String[0];
    }

    /**
     * 已注册进程数；不可用时返回 0。
     */
    public int getClientCount() {
        ILinkManager service = getService();
        if (service == null) {
            return 0;
        }
        try {
            return service.getClientCount();
        } catch (RemoteException e) {
            onRemoteException(e);
        } catch (RuntimeException e) {
            onRemoteException(e);
        }
        return 0;
    }

    /**
     * 已注册进程的结构化快照。解析失败的行会被丢弃（宁可少一条，也不要在列表里放一条
     * 点不动的僵尸项）。
     */
    @NonNull
    public List<Client> getClientList() {
        String[] rows = getClients();
        if (rows.length == 0) {
            return Collections.emptyList();
        }
        List<Client> result = new ArrayList<>(rows.length);
        for (String row : rows) {
            Client client = Client.parse(row);
            if (client != null) {
                result.add(client);
            }
        }
        return result;
    }

    /**
     * 要求某个进程自杀。
     *
     * @param pid 目标 pid，必须 {@code > 0}；广播请用 {@link #quitAll()} —— 服务端的
     *            {@code quit(0)} 刻意返回 0 而不是广播，避免「pid 传 0 意外杀光」
     * @return 成功送达的进程数（0 表示失败或参数非法）
     */
    public int quit(int pid) {
        if (pid <= 0) {
            return 0;
        }
        ILinkManager service = getService();
        if (service == null) {
            return 0;
        }
        try {
            return service.quit(pid);
        } catch (RemoteException e) {
            onRemoteException(e);
        } catch (RuntimeException e) {
            onRemoteException(e);
        }
        return 0;
    }

    /**
     * 广播自杀请求给所有已注册进程；返回成功送达的进程数。
     */
    public int quitAll() {
        ILinkManager service = getService();
        if (service == null) {
            return 0;
        }
        try {
            return service.quitAll();
        } catch (RemoteException e) {
            onRemoteException(e);
        } catch (RuntimeException e) {
            onRemoteException(e);
        }
        return 0;
    }

    /**
     * 下发需要隐藏的 so 列表（<b>整份替换，不是追加</b>）。
     *
     * <p>列表项 {@code libfoo.so} / {@code libfoo} / {@code foo} 等价。传空数组表示清空
     * 名单；需要保留内置名单时请显式把它一起传进来（服务端默认见
     * {@code LinkEncapsulation.getDefaultHiddenLibraries()}）。</p>
     *
     * <p>只换「隐藏」那一份表，框架的自身库 / shim 解包表 / 自有目录
     * 仍然沿用 {@code LinkEncapsulation.pushLibrarySets()} 下发的那一份。</p>
     *
     * @return 成功推送的进程数；{@code null} 视为非法参数，直接返回 0（不清空名单）
     */
    public int setHiddenLibraries(@Nullable String... libraries) {
        if (libraries == null) {
            return 0;
        }
        List<String> list = new ArrayList<>(libraries.length);
        Collections.addAll(list, libraries);
        return setHiddenLibraries(list);
    }

    /**
     * {@link #setHiddenLibraries(String...)} 的集合形式，语义同样是整份替换。
     *
     * @return 成功推送的进程数
     */
    public int setHiddenLibraries(@Nullable List<String> libraries) {
        ILinkManager service = getService();
        if (service == null) {
            return 0;
        }
        // null 与空集合语义不同：null 是「没传」，空集合才是「清空名单」。
        String[] rows = libraries == null ? null : libraries.toArray(new String[0]);
        try {
            return service.setHiddenLibraries(rows);
        } catch (RemoteException e) {
            onRemoteException(e);
        } catch (RuntimeException e) {
            onRemoteException(e);
        }
        return 0;
    }

    /**
     * 反向调用指定进程里注册的 native 函数。
     *
     * <p>载荷上限见 native 侧 {@code kMaxPayload}（64KB），超限时对方回空数组而不是截断；
     * 这里统一返回 {@code null} 表示「失败或没有回包」。</p>
     *
     * @param functionId native 侧 {@code link_registry} 注册的函数号
     * @param payload    请求字节，可为 {@code null}
     * @return 回包字节；失败或没有回包时为 {@code null}
     */
    @Nullable
    public byte[] invokeClient(int pid, int functionId, @Nullable byte[] payload) {
        if (pid <= 0) {
            return null;
        }
        ILinkManager service = getService();
        if (service == null) {
            return null;
        }
        try {
            return service.invokeClient(pid, functionId, payload);
        } catch (RemoteException e) {
            onRemoteException(e);
        } catch (RuntimeException e) {
            onRemoteException(e);
        }
        return null;
    }

    /**
     * 丢弃缓存的代理。
     *
     * <p>服务端进程被冻结或重启后，旧 binder 可能仍然 {@code isBinderAlive() == true}
     * （冻结时进程没死）。{@link BlackManager#getService()} 只能识别「死亡」，识别不了
     * 「冻结但活着」，所以拿到异常后必须主动让 {@link ServicesMain} 丢掉这个 binder。</p>
     */
    public void invalidate() {
        resetService();
        ServicesMain.getInstance().invalidate(ServicesNames.LINK_MANAGER);
    }

    private void onRemoteException(Throwable e) {
        // 不管是 DEAD_OBJECT 还是冻结（"Transaction failed because process frozen"），
        // 都说明缓存的 binder 已经不可用：一并丢掉，下次重新走 BindProvider ——
        // 这一步会顺带让系统把 :black 拉回前台/重新启动。
        invalidate();
        Log.w(TAG, "link manager call failed", e);
    }

    /**
     * 一条已注册进程记录。
     *
     * <p>字段与 native 侧 {@code link_service.cpp} 拼串的顺序严格一致。被
     * {@code libvmpreload.so} 注入的进程（有 ART 的访客进程、exec 出来的 {@code sh}、
     * fork 出来的子进程）都走同一条 socket 通道注册上来，因此这里不区分来源。</p>
     */
    public static final class Client {

        public final int pid;
        public final int vpid;
        /**
         * 父进程的 vpid；-1 表示这是虚拟应用的主进程。
         */
        public final int parentVpid;
        public final int vuid;
        public final int userId;
        /**
         * 可能是空串：exec 出来的 native 子进程只有祖先链归属，未必知道包名。
         */
        @NonNull
        public final String packageName;
        /**
         * 可能是空串，同上。
         */
        @NonNull
        public final String processName;

        private Client(int pid, int vpid, int parentVpid, int vuid, int userId,
                       @NonNull String packageName, @NonNull String processName) {
            this.pid = pid;
            this.vpid = vpid;
            this.parentVpid = parentVpid;
            this.vuid = vuid;
            this.userId = userId;
            this.packageName = packageName;
            this.processName = processName;
        }

        /**
         * 解析一行快照。字段不足、pid 非法或数字段解析失败时返回 {@code null}。
         */
        @Nullable
        public static Client parse(@Nullable String row) {
            if (row == null) {
                return null;
            }
            // 包名与进程名里不会有逗号，所以按逗号切分是安全的；进程名可能为空，
            // 因此限制段数而不是要求必须有 7 段有效内容。
            String[] parts = row.split(",", FIELD_COUNT);
            if (parts.length < FIELD_COUNT) {
                return null;
            }
            int pid;
            int vpid;
            int parentVpid;
            int vuid;
            int userId;
            try {
                pid = Integer.parseInt(parts[FIELD_PID].trim());
                vpid = Integer.parseInt(parts[FIELD_VPID].trim());
                parentVpid = Integer.parseInt(parts[FIELD_PARENT_VPID].trim());
                vuid = Integer.parseInt(parts[FIELD_VUID].trim());
                userId = Integer.parseInt(parts[FIELD_USER_ID].trim());
            } catch (NumberFormatException e) {
                return null;
            }
            if (pid <= 0) {
                return null;
            }
            return new Client(pid, vpid, parentVpid, vuid, userId,
                    parts[FIELD_PACKAGE_NAME], parts[FIELD_PROCESS_NAME]);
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

        /**
         * 列表主标题：优先进程名，其次包名，最后退回 pid。
         */
        @NonNull
        public String displayName() {
            if (!processName.isEmpty()) {
                return processName;
            }
            if (!packageName.isEmpty()) {
                return packageName;
            }
            return "pid " + pid;
        }

        /**
         * 副标题：包名 + 各类 id，方便排查哪个进程没退干净。
         */
        @NonNull
        public String detail() {
            StringBuilder builder = new StringBuilder();
            if (!packageName.isEmpty()) {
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

        @NonNull
        @Override
        public String toString() {
            return displayName() + " (" + detail() + ")";
        }
    }
}
