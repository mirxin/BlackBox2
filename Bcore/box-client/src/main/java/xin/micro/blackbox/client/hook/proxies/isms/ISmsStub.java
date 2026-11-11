package xin.micro.blackbox.client.hook.proxies.isms;


import mirror.android.os.ServiceManager;
import mirror.com.android.internal.telephony.ISms;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceSpecPkgMethodHook;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.isms.ISmsStub}.
 *
 * <p>SMS service. Rewrites the calling package for both the legacy and the per-subscriber API
 * variants so a vapp cannot send/read SMS as another package.</p>
 */
public class ISmsStub extends BinderInvocationStub {

    private static final String SERVICE = "isms";

    public ISmsStub() {
        super(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected Object getWho() {
        return ISms.Stub.asInterface.call(ServiceManager.getService.call(SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE);
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        // module 的 minSdk 是 23（Android 6 = M），所以这里只需要 M 这一支：
        // 原来还挂着 `>= LOLLIPOP` 与 `>= JELLY_BEAN_MR2` 两个分支，在当前 minSdk 下
        // 永远不可达；而 LOLLIPOP 那支曾把「无 subscriber 重载」再注册一遍，
        // 因 addMethodHook 是 Map.put，等于给排查时留下两份同名项（那是上一轮已清掉的）。
        //
        // 注册的方法名与 AOSP ISms.aidl 的 M+ 签名一一对应（第二个参数是 callingPackage，
        // 必须换成宿主包名，否则 TelephonyRegistry 的包名校验会抛 SecurityException）。
        addMethodHook(new ReplaceSpecPkgMethodHook("getAllMessagesFromIccEfForSubscriber", 1));
        addMethodHook(new ReplaceSpecPkgMethodHook("updateMessageOnIccEfForSubscriber", 1));
        addMethodHook(new ReplaceSpecPkgMethodHook("copyMessageToIccEfForSubscriber", 1));
        addMethodHook(new ReplaceSpecPkgMethodHook("sendDataForSubscriber", 1));
        addMethodHook(new ReplaceSpecPkgMethodHook("sendDataForSubscriberWithSelfPermissions", 1));
        addMethodHook(new ReplaceSpecPkgMethodHook("sendTextForSubscriber", 1));
        addMethodHook(new ReplaceSpecPkgMethodHook("sendTextForSubscriberWithSelfPermissions", 1));
        addMethodHook(new ReplaceSpecPkgMethodHook("sendMultipartTextForSubscriber", 1));
        addMethodHook(new ReplaceSpecPkgMethodHook("sendStoredText", 1));
        addMethodHook(new ReplaceSpecPkgMethodHook("sendStoredMultipartText", 1));
    }
}
