package xin.micro.blackboxa.data;

import android.os.Bundle;
import android.os.IBinder;
import android.os.RemoteException;
import android.util.Log;

import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.server.link.ILinkManager;
import xin.micro.blackbox.share.ServicesNames;
import xin.micro.blackbox.utils.compat.BundleCompat;
import xin.micro.blackbox.utils.provider.ProviderCall;

/**
 * 读取宿主 :black 进程里 native link 注册表的入口。
 *
 * <p>注册表本身在 native（{@code link_service.cpp}），app 是独立 APK 进程，没有 native
 * 句柄，因此必须绕一圈：{@code BindProvider} 的 {@code VM} 调用 → 服务名
 * {@link ServicesNames#LINK_MANAGER} → 拿到 {@link ILinkManager} 的 Binder 代理。
 *
 * <p>所有方法都吞掉异常：link 不可用（老系统、服务端还没起来、用户没跑过任何虚拟
 * 应用）时返回空列表 / 0 / null，UI 侧不需要判断平台。
 */
public final class LinkRepository {

    private static final String TAG = "LinkRepository";

    /** BindProvider 的固定 method / extras，与 {@code BindProvider} 里的常量一致。 */
    private static final String METHOD_VM = "VM";
    private static final String KEY_SERVER_NAME = "_VM_|_server_name_";
    private static final String KEY_SERVER = "_VM_|_server_";

    /**
     * 缓存的代理。服务端进程被杀后旧代理会变成 DEAD_OBJECT，这里每次拿到都校验一次
     * {@code isBinderAlive()}，失效就重新取。
     */
    private static volatile ILinkManager manager;

    private LinkRepository() {
    }

    /**
     * 取（或重新取）服务端代理。失败返回 null。
     *
     * <p>不要在 UI 线程调用：{@link ProviderCall#callSafely} 会做一次跨进程
     * ContentProvider 调用，最坏情况下会重试 5 次。
     */
    public static ILinkManager getManager() {
        ILinkManager manager = LinkRepository.manager;
        if (manager != null && manager.asBinder().isBinderAlive()) {
            return manager;
        }
        synchronized (LinkRepository.class) {
            manager = LinkRepository.manager;
            if (manager != null && manager.asBinder().isBinderAlive()) {
                return manager;
            }
            manager = resolve();
            LinkRepository.manager = manager;
            return manager;
        }
    }

    private static ILinkManager resolve() {
        try {
            Bundle bundle = new Bundle();
            bundle.putString(KEY_SERVER_NAME, ServicesNames.LINK_MANAGER);
            Bundle result = ProviderCall.callSafely(StubManifest.getBindProvider(), METHOD_VM,
                    null, bundle);
            if (result == null) {
                Log.w(TAG, "the bind provider returned nothing");
                return null;
            }
            IBinder binder = BundleCompat.getBinder(result, KEY_SERVER);
            if (binder == null || !binder.isBinderAlive()) {
                // 服务端进程还没起来（用户从没启动过虚拟应用），或者这个宿主版本
                // 没有 LINK_MANAGER 服务。
                Log.w(TAG, "the link manager service is not published by the host");
                return null;
            }
            return ILinkManager.Stub.asInterface(binder);
        } catch (Throwable e) {
            Log.w(TAG, "unable to resolve the link manager service", e);
            return null;
        }
    }

    /** 丢弃缓存（服务端重启、下拉刷新时用）。 */
    public static void invalidate() {
        synchronized (LinkRepository.class) {
            manager = null;
        }
    }

    /**
     * 已注册的进程快照。每项是
     * {@code "pid,vpid,parentVpid,vuid,userId,packageName,processName"}。
     */
    public static List<LinkProcess> getProcesses() {
        ILinkManager manager = getManager();
        if (manager == null) {
            return new ArrayList<>(0);
        }
        try {
            String[] rows = manager.getClients();
            if (rows == null || rows.length == 0) {
                return new ArrayList<>(0);
            }
            List<LinkProcess> result = new ArrayList<>(rows.length);
            for (String row : rows) {
                LinkProcess process = LinkProcess.parse(row);
                if (process != null) {
                    result.add(process);
                }
            }
            return result;
        } catch (RemoteException | RuntimeException e) {
            // 服务端刚死：丢掉缓存，下次调用会重新解析。
            Log.w(TAG, "unable to read the registered process list", e);
            invalidate();
            return new ArrayList<>(0);
        }
    }

    /** 要求某个进程自杀；返回成功送达数（0 表示失败）。 */
    public static int quit(int pid) {
        ILinkManager manager = getManager();
        if (manager == null) {
            return 0;
        }
        try {
            return manager.quit(pid);
        } catch (RemoteException | RuntimeException e) {
            Log.w(TAG, "unable to ask pid " + pid + " to quit", e);
            invalidate();
            return 0;
        }
    }

    /** 广播自杀请求给所有已注册进程；返回成功送达数。 */
    public static int quitAll() {
        ILinkManager manager = getManager();
        if (manager == null) {
            return 0;
        }
        try {
            return manager.quitAll();
        } catch (RemoteException | RuntimeException e) {
            Log.w(TAG, "unable to broadcast the quit request", e);
            invalidate();
            return 0;
        }
    }

    /** 下发需要隐藏的 so 列表；返回成功推送的进程数。 */
    public static int setHiddenLibraries(String[] libraries) {
        ILinkManager manager = getManager();
        if (manager == null) {
            return 0;
        }
        try {
            return manager.setHiddenLibraries(libraries);
        } catch (RemoteException | RuntimeException e) {
            Log.w(TAG, "unable to push the hidden library list", e);
            invalidate();
            return 0;
        }
    }
}
