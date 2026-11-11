package xin.micro.blackbox.client.hook.proxies.app;

import android.os.IBinder;

import java.lang.reflect.Method;

import mirror.android.app.role.IRoleManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * 角色管理服务（{@code IRoleManager}，Android 10+）代理。
 *
 * <p>{@code RoleManager} 是「默认浏览器 / 默认短信 / 默认桌面 / 默认数字助理」的官方入口，
 * 大量应用在启动时会调 {@code isRoleAvailable} / {@code isRoleHeld} /
 * {@code getRoleHolders}。这些接口的第一个参数都是 {@code callingPackage}：</p>
 *
 * <ul>
 *   <li>访客传自己的包名，{@code RoleManagerService} 用它做
 *       {@code checkCallerIsSameApp} 与权限判定，包名和宿主 uid 对不上 →
 *       {@code SecurityException: Package <guest> does not belong to uid <host>}；</li>
 *   <li>{@code isRoleHeld(role, packageName)} 里被问的包名也是访客自己的，真实服务只认识
 *       宿主包名，于是恒返回 false —— 访客「我是不是默认浏览器」永远答否，
 *       对应功能入口被禁用。</li>
 * </ul>
 *
 * <p>处理方式与 {@code SearchManagerStub} 一致：把「等于已安装访客包名」的 String 参数换成
 * 宿主包名。不改非包名字符串（role 名也是 String，必须精确匹配才替换）。</p>
 *
 * <p>服务名常量是 {@code Context.ROLE_SERVICE}（API 29+），低版本没有该服务，
 * {@code getWho()} 返回 null 后基类会安全跳过注入。</p>
 */
public class RoleManagerStub extends BinderInvocationStub {

    public static final String TAG = "RoleManagerStub";

    /** {@code Context.ROLE_SERVICE}；低版本 android.jar 里没有这个常量，用字面量。 */
    private static final String SERVICE_NAME = "role";

    public RoleManagerStub() {
        super(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected Object getWho() {
        if (!BuildCompat.isQ()) {
            return null;
        }
        IBinder binder = ServiceManager.getService.call(SERVICE_NAME);
        if (binder == null || IRoleManager.Stub.asInterface == null) {
            return null;
        }
        return IRoleManager.Stub.asInterface.call(binder);
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE_NAME);
    }

    @Override
    public boolean isBadEnv() {
        return IRoleManager.Stub.TYPE == null || IRoleManager.Stub.asInterface == null;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        for (String name : ROLE_CALLS) {
            addMethodHook(new ReplaceGuestPackageHook(name));
        }
    }

    /** 所有带 {@code callingPackage} / 目标包名的角色接口。 */
    private static final String[] ROLE_CALLS = {
            "isRoleAvailable",
            "isRoleHeld",
            "getRoleHolders",
            "getRoleHoldersAsUser",
            "addRoleHolderAsUser",
            "removeRoleHolderAsUser",
            "clearRoleHoldersAsUser",
            "getDefaultApplication",
            "setDefaultApplication",
            "isRoleVisible",
            "getRoleHoldersForUser",
    };

    /** 把「等于已安装访客包名」的 String 参数换成宿主包名。 */
    private static final class ReplaceGuestPackageHook extends StaticMethodHook {

        private ReplaceGuestPackageHook(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null) {
                String host = ProcessCore.getInstance().getHostPackageName();
                for (int i = 0; i < args.length; i++) {
                    if (!(args[i] instanceof String)) {
                        continue;
                    }
                    String value = (String) args[i];
                    if (value.equals(host)) {
                        continue;
                    }
                    if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                        args[i] = host;
                    }
                }
            }
            return super.hook(who, method, args);
        }
    }
}
