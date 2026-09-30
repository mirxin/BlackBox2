package xin.micro.blackbox.client.hook.proxies.app;

import android.content.Context;

import java.lang.reflect.Method;

import mirror.android.app.ILocaleManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Created by Micro on 2026/09/30.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 * <p>
 * Android 13+ 的 per-app locale（{@link android.app.LocaleManager}）适配。
 * <p>
 * 问题：{@code LocaleManagerService} 用
 * <pre>
 *     callingUid == getPackageUid(packageName)
 * </pre>
 * 来判断调用者是否在操作“自己”。vapp 在 BlackBox 里跑在宿主 uid 下，而
 * {@code LocaleManager} 传出去的却是 vapp 自己的包名（如 tv.danmaku.bili），
 * 两者对不上，系统就要求 {@code CHANGE_CONFIGURATION} 权限：
 * <pre>
 *     SecurityException: setApplicationLocales: Neither user 10205 nor current
 *     process has android.permission.CHANGE_CONFIGURATION.
 * </pre>
 * 这个异常发生在 bilibili {@code Localization.<clinit>} 里，会把类初始化搞挂，
 * 后续所有 {@code Localization} 引用都变成 {@code NoClassDefFoundError} 并闪退。
 * <p>
 * 处理方式和 {@code SettingsProviderStub} / {@code RestrictionsManagerStub} 一致：
 * 把包名参数改写成宿主包名，让 uid 校验通过。
 */
public class LocaleManagerStub extends BinderInvocationStub {

    public LocaleManagerStub() {
        super(ServiceManager.getService.call(Context.LOCALE_SERVICE));
    }

    @Override
    protected Object getWho() {
        return ILocaleManager.Stub.asInterface.call(
                ServiceManager.getService.call(Context.LOCALE_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.LOCALE_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new RewritePackageName("setApplicationLocales"));
        addMethodHook(new RewritePackageName("getApplicationLocales"));
    }

    static class RewritePackageName extends MethodHook {

        private final String mMethodName;

        RewritePackageName(String methodName) {
            mMethodName = methodName;
        }

        @Override
        protected String getMethodName() {
            return mMethodName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                // 把 vapp 包名换成宿主包名，否则系统会认为调用者在操作别的应用。
                args[0] = ProcessCore.getInstance().getHostPackageName();
            }
            return method.invoke(who, args);
        }
    }
}
