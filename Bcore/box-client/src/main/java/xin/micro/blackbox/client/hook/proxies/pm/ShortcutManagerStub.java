package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.Context;
import android.content.Intent;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

import mirror.android.content.pm.IShortcutService;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * {@code IShortcutService} 代理（快捷方式 / 固定到桌面）。
 *
 * <p>原来的实现「全部拦截」——{@code requestPinShortcut}/{@code setDynamicShortcuts}/
 * {@code addDynamicShortcuts} 恒返回 true，{@code createShortcutResultIntent} 恒返回空
 * {@link Intent}；同时 {@code invoke()} 里 {@code replaceAllAppPkg(args)} 会把这个包名改成
 * 宿主包名。两者叠加的后果：</p>
 *
 * <ul>
 *   <li>访客调「固定到桌面」看起来成功了（返回 true），实际系统里什么都没建；</li>
 *   <li>{@code createShortcutResultIntent} 返回的 Intent 里没有任何
 *       {@code EXTRA_SHORTCUT_INTENT} / {@code EXTRA_SHORTCUT_ID}，调用方
 *       {@code getParcelableExtra(...)} 拿到 null，常见写法直接 NPE；</li>
 *   <li>读接口（{@code getShortcuts} / {@code getMaxShortcutCountPerActivity} /
 *       {@code isRequestPinItemSupported}）被改写成宿主包名，于是访客拿到的是<b>宿主</b>的
 *       快捷方式数量与配额，长按菜单里显示别的应用的快捷方式。</li>
 * </ul>
 *
 * <p>现在的策略：</p>
 * <ul>
 *   <li>虚拟包 → 读接口回答「空 / 合理的数值」，写接口回答 true 但<b>不</b>改包名（改了也没用，
 *       虚拟包在真实服务里不存在，反而会污染宿主自己的动态快捷方式）；</li>
 *   <li>宿主/系统包 → 完全交给真实服务，不拦截。</li>
 * </ul>
 */
public class ShortcutManagerStub extends BinderInvocationStub {

    public ShortcutManagerStub() {
        super(ServiceManager.getService.call(Context.SHORTCUT_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IShortcutService.Stub.asInterface.call(
                ServiceManager.getService.call(Context.SHORTCUT_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.SHORTCUT_SERVICE);
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        // 读接口：虚拟包没有任何持久化快捷方式，给「空」而不是让真实服务抛
        // NameNotFoundException / SecurityException。
        addMethodHook(new EmptySliceIfVirtualHook("getShortcuts"));
        addMethodHook(new EmptySliceIfVirtualHook("getShortcutConfigActivities"));
        addMethodHook(new EmptySliceIfVirtualHook("getShareTargets"));
        addMethodHook(new EmptyIfVirtualHook("hasShareTargets", Boolean.FALSE));
        addMethodHook(new EmptyIfVirtualHook("hasShortcutHostPermission", Boolean.FALSE));

        // 配额类：给一个不会触发客户端「超出配额」分支的数值。
        addMethodHook(new EmptyIfVirtualHook("getMaxShortcutCountPerActivity", 15));
        addMethodHook(new EmptyIfVirtualHook("getRemainingCallCount", Integer.MAX_VALUE));
        addMethodHook(new EmptyIfVirtualHook("getRateLimitResetTime", 0L));
        addMethodHook(new EmptyIfVirtualHook("getIconMaxDimensions", 96));
        addMethodHook(new EmptyIfVirtualHook("isRequestPinItemSupported", Boolean.TRUE));

        // 写接口：假装成功（系统里本来就没有虚拟包的快捷方式可写），
        // 并且不改包名 —— 改了会污染宿主自己的快捷方式。
        addMethodHook(new ResultStaticMethodHook("requestPinShortcut", Boolean.TRUE));
        addMethodHook(new ResultStaticMethodHook("setDynamicShortcuts", Boolean.TRUE));
        addMethodHook(new ResultStaticMethodHook("addDynamicShortcuts", Boolean.TRUE));
        addMethodHook(new ResultStaticMethodHook("updateShortcuts", Boolean.TRUE));
        addMethodHook(new ResultStaticMethodHook("pushDynamicShortcut", null));
        addMethodHook(new ResultStaticMethodHook("reportShortcutUsed", null));
        addMethodHook(new ResultStaticMethodHook("pinShortcuts", null));
        addMethodHook(new ResultStaticMethodHook("removeDynamicShortcuts", null));
        addMethodHook(new ResultStaticMethodHook("removeAllDynamicShortcuts", null));
        addMethodHook(new ResultStaticMethodHook("disableShortcuts", null));
        addMethodHook(new ResultStaticMethodHook("enableShortcuts", null));
        // createShortcutResultIntent 会给调用方写回 EXTRA_SHORTCUT_INTENT / EXTRA_SHORTCUT_ID；
        // 返回空 Intent 会让调用方拿到 null extra。这里让真实服务去构建（它会按包名找
        // 快捷方式，虚拟包找不到就返回 null，调用方的既判空分支才是正常路径）。
        addMethodHook(new CreateShortcutResultIntentHook());
    }

    /**
     * 该方法的参数字符串里是否有「装着」的虚拟包。
     *
     * <p>这个服务几乎所有接口的第一个参数都是 {@code callingPackage}（被
     * {@code ContextFixer} 改成了宿主包名），真正的目标包名在第二个参数。
     * 所以判断要扫全部 String，而不是只看第一个。</p>
     */
    private static boolean targetsVirtualPackage(Object[] args) {
        if (args == null) {
            return false;
        }
        String host = xin.micro.blackbox.share.process.ProcessCore.getInstance()
                .getHostPackageName();
        for (Object arg : args) {
            if (arg instanceof String) {
                String value = (String) arg;
                if (value.isEmpty() || value.equals(host)) {
                    continue;
                }
                if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                    return true;
                }
            }
        }
        return false;
    }

    /** 虚拟包 → 返回空 {@code ParceledListSlice}；否则交给真实服务。 */
    static class EmptySliceIfVirtualHook extends MethodHook {
        private final String mName;

        EmptySliceIfVirtualHook(String name) {
            this.mName = name;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (targetsVirtualPackage(args)) {
                return ParceledListSliceCompat.create(Collections.emptyList());
            }
            return method.invoke(who, args);
        }
    }

    /** 虚拟包 → 返回给定值；否则交给真实服务。 */
    static class EmptyIfVirtualHook extends MethodHook {
        private final String mName;
        private final Object mResult;

        EmptyIfVirtualHook(String name, Object result) {
            this.mName = name;
            this.mResult = result;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (targetsVirtualPackage(args)) {
                return mResult;
            }
            return method.invoke(who, args);
        }
    }

    /**
     * {@code createShortcutResultIntent}：虚拟包没有真实快捷方式，返回带最小 extra 的空 Intent。
     *
     * <p>直接把真实服务的结果透传会让虚拟包拿不到任何东西（服务端按包名找不到快捷方式，
     * 返回 null），而客户端普遍不判空。这里构造一个「形状正确、内容为空」的 Intent。</p>
     */
    static class CreateShortcutResultIntentHook extends MethodHook {
        @Override
        protected String getMethodName() {
            return "createShortcutResultIntent";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (!targetsVirtualPackage(args)) {
                return method.invoke(who, args);
            }
            Intent intent = new Intent();
            // EXTRA_SHORTCUT_ID 是 createShortcutResultIntent 的唯一约定字段（调用方靠它
            // 把结果和自己的请求对上）；名字用字面量，避免碰到已废弃的
            // Intent.EXTRA_SHORTCUT_NAME（部分 ROM 的 lint 会把它当错误）。
            intent.putExtra(Intent.EXTRA_SHORTCUT_ID, "blackbox-virtual");
            intent.putExtra("android.intent.extra.shortcut.NAME", guestLabel());
            return intent;
        }
    }

    private static String guestLabel() {
        String pkg = BClient.getVPackageName();
        return pkg != null ? pkg : "virtual";
    }

    /** 供诊断：当前服务端里的虚拟快捷方式（永远为空，仅保持接口对称）。 */
    static List<String> virtualShortcutIds() {
        return new ArrayList<>();
    }
}
