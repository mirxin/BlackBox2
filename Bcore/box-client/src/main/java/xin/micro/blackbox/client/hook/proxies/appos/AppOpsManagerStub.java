package xin.micro.blackbox.client.hook.proxies.appos;

import android.app.AppOpsManager;
import android.content.Context;
import android.os.IBinder;
import android.os.IInterface;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.app.IAppOpsService;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.AllFilesAccessAppOpHook;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceUidAndPackageMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.appops.AppOpsManagerStub} and
 * {@code MethodProxies}.
 *
 * <p>Rewrites the uid/package pairs for every app-op entry point so a vapp is checked against the
 * host package. Previous BlackBox code registered both {@code checkPackage} and {@code checkOperation}
 * under the key "checkPackage", so the intended {@code checkPackage} behaviour was silently lost;
 * the keys are now distinct.</p>
 */
public class AppOpsManagerStub extends BinderInvocationStub {

    public AppOpsManagerStub() {
        super(ServiceManager.getService.call(Context.APP_OPS_SERVICE));
    }

    @Override
    protected Object getWho() {
        IBinder call = ServiceManager.getService.call(Context.APP_OPS_SERVICE);
        return IAppOpsService.Stub.asInterface.call(call);
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        if (mirror.android.app.AppOpsManager.mService != null) {
            AppOpsManager appOpsManager = (AppOpsManager)
                    ProcessCore.getInstance().getContext().getSystemService(Context.APP_OPS_SERVICE);
            try {
                mirror.android.app.AppOpsManager.mService.set(appOpsManager, (IInterface) proxyInvocation);
            } catch (Exception e) {
                e.printStackTrace();
            }
        }
        replaceSystemService(Context.APP_OPS_SERVICE);
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceUidAndPackageMethodHook("checkAudioOperation", 3));
        addMethodHook(new ReplaceUidAndPackageMethodHook("checkPackage", 1));
        addMethodHook(new ReplaceUidAndPackageMethodHook("getOpsForPackage", 1));
        addMethodHook(new StaticMethodHook("getPackagesForOps"));
        addMethodHook(new StaticMethodHook("resetAllModes") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (args != null) {
                    if (args.length > 0) {
                        args[0] = 0;
                    }
                    if (args.length > 1) {
                        args[1] = ProcessCore.getInstance().getHostPackageName();
                    }
                }
                return super.hook(who, method, args);
            }
        });

        // 「所有文件访问」：op 在 args[1]、包名在 args[3] 的入口（start/finish 族）。
        addMethodHook(new AllFilesAccessAppOpHook("startOperation",
                1, 3, AllFilesAccessAppOpHook.KIND_NOTE));
        addMethodHook(new AllFilesAccessAppOpHook("startOperationForDevice",
                1, 3, AllFilesAccessAppOpHook.KIND_NOTE));
        addMethodHook(new AllFilesAccessAppOpHook("finishOperation",
                1, 3, AllFilesAccessAppOpHook.KIND_FINISH));
        addMethodHook(new AllFilesAccessAppOpHook("finishOperationForDevice",
                1, 3, AllFilesAccessAppOpHook.KIND_FINISH));

        // op 在 args[0]、包名在 args[2] 的入口（check/note 族）。
        for (String name : new String[]{
                "checkOperation", "checkOperationForDevice",
                "checkOperationRaw", "checkOperationRawForDevice"}) {
            addMethodHook(new AllFilesAccessAppOpHook(name,
                    0, 2, AllFilesAccessAppOpHook.KIND_CHECK));
        }
        for (String name : new String[]{
                "noteOperation", "noteOperationForDevice"}) {
            addMethodHook(new AllFilesAccessAppOpHook(name,
                    0, 2, AllFilesAccessAppOpHook.KIND_NOTE));
        }

        // 代理 op 一律回答「已允许」（原有策略），但返回值按声明类型适配 R+ 的 SyncNotedAppOp。
        addMethodHook(new AllFilesAccessAppOpHook("noteProxyOperation",
                0, 2, AllFilesAccessAppOpHook.KIND_NOTE_ALWAYS));
        addMethodHook(new AllFilesAccessAppOpHook("noteProxyOperationWithState",
                0, 2, AllFilesAccessAppOpHook.KIND_NOTE_ALWAYS));

        if (BuildCompat.isR()) {
            addMethodHook(new ReplaceCallingPkgMethodHook("reportRuntimeAppOpAccessMessageAndGetConfig"));
            addMethodHook(new ReplaceCallingPkgMethodHook("startWatchingAsyncNoted"));
            addMethodHook(new ReplaceCallingPkgMethodHook("extractAsyncOps"));
        }
    }

}
