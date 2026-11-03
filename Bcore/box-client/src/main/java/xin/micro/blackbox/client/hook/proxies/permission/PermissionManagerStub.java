package xin.micro.blackbox.client.hook.proxies.permission;

import android.os.IInterface;
import android.util.Log;

import mirror.android.app.ActivityThread;
import mirror.android.os.ServiceManager;
import mirror.android.permission.IPermissionManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.AllFilesAccessPermissionHook;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.permission.PermissionManagerStub}.
 *
 * <p>Android 11+ permission manager. Rewrites the package for
 * {@code checkDeviceIdentifierAccess} so device-identifier access checks are attributed to the
 * host package rather than the vapp.</p>
 *
 * <p>同时负责「所有文件访问」的权限侧放行：{@code PackageManager.checkPermission} /
 * {@code ActivityManager.checkComponentPermission} 这一类调用最终都落到
 * {@link IPermissionManager} 的 {@code checkPermission} / {@code checkUidPermission}。</p>
 */
public class PermissionManagerStub extends BinderInvocationStub {

    private static final String TAG = "PermissionManagerStub";

    private static final String SERVICE = "permissionmgr";

    public PermissionManagerStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        return IPermissionManager.Stub.asInterface.call(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE);
        // ActivityThread.getPermissionManager() 会把 IPermissionManager 缓存在静态字段里，
        // 只改 ServiceManager 的缓存不够：进程启动早期就取过一次的进程仍然拿着真 binder。
        try {
            ActivityThread.sPermissionManager.set((IInterface) proxyInvocation);
        } catch (Throwable t) {
            Log.w(TAG, "cannot replace ActivityThread.sPermissionManager: " + t);
        }
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceCallingPkgMethodHook("checkDeviceIdentifierAccess"));
        // 「所有文件访问」恒授予。其它权限保持原样（不改包名）：虚拟环境里访客本来就有权
        // 以自己包名去问，改写包名会让它拿到宿主的权限结论，超出本 Hook 的职责范围。
        addMethodHook(new AllFilesAccessPermissionHook("checkPermission"));
        addMethodHook(new AllFilesAccessPermissionHook("checkUidPermission"));
    }
}
