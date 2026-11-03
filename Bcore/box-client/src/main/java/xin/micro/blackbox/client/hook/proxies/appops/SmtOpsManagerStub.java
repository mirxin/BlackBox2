package xin.micro.blackbox.client.hook.proxies.appops;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.AllFilesAccessAppOpHook;
import xin.micro.blackbox.client.hook.base.ReplaceUidAndPackageMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.appops.SmtOpsManagerStub}, which
 * reuses VirtualBox's app-ops {@code MethodProxies} on the Samsung {@code smtops} service.
 * Registered only when the mirror resolves on the device.
 */
public class SmtOpsManagerStub extends BinderInvocationStub {

    private static final String SERVICE = "smtops";

    public SmtOpsManagerStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        if (mirror.com.android.internal.app.ISmtOpsService.Stub.asInterface == null) {
            return null;
        }
        return mirror.com.android.internal.app.ISmtOpsService.Stub.asInterface.call(
                ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE);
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

        // 与 AppOpsManagerStub 保持同一套「所有文件访问」放行策略（见 AllFilesAccessAppOpHook）。
        addMethodHook(new AllFilesAccessAppOpHook("startOperation",
                1, 3, AllFilesAccessAppOpHook.KIND_NOTE));
        addMethodHook(new AllFilesAccessAppOpHook("startOperationForDevice",
                1, 3, AllFilesAccessAppOpHook.KIND_NOTE));
        addMethodHook(new AllFilesAccessAppOpHook("finishOperation",
                1, 3, AllFilesAccessAppOpHook.KIND_FINISH));
        addMethodHook(new AllFilesAccessAppOpHook("finishOperationForDevice",
                1, 3, AllFilesAccessAppOpHook.KIND_FINISH));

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

        addMethodHook(new AllFilesAccessAppOpHook("noteProxyOperation",
                0, 2, AllFilesAccessAppOpHook.KIND_NOTE_ALWAYS));
        addMethodHook(new AllFilesAccessAppOpHook("noteProxyOperationWithState",
                0, 2, AllFilesAccessAppOpHook.KIND_NOTE_ALWAYS));
    }
}
