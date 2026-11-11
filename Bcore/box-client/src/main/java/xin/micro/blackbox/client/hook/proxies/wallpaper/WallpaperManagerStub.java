package xin.micro.blackbox.client.hook.proxies.wallpaper;

import android.content.Context;
import android.os.IBinder;

import java.lang.reflect.Method;

import mirror.android.app.IWallpaperManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * 壁纸服务（{@code IWallpaperManager}）代理。
 *
 * <p>之前<b>没有</b>这个 stub，访客一调壁纸相关接口就带着访客包名落到系统：</p>
 *
 * <ul>
 *   <li>{@code isWallpaperSupported(callingPackage)} /
 *       {@code isSetWallpaperAllowed(callingPackage)} 会走
 *       {@code UserManager.isUserUnlocked()} + 包名身份校验，访客包名与宿主 uid 对不上，
 *       Android 14+ 上返回 false —— 访客里的「设为壁纸」按钮被永久禁用；</li>
 *   <li>{@code getWallpaper(callingPkg, ...)} 把包名写进
 *       {@code WallpaperManagerService} 的调用者记录，部分 ROM 上直接抛
 *       {@code SecurityException: Package <guest> does not belong to uid <host>}；</li>
 *   <li>{@code clearWallpaper(callingPackage, which, userId)} 同理。</li>
 * </ul>
 *
 * <p>这里把 callingPackage 一族统一换成宿主包名（访客本来就在宿主 uid 下运行，
 * 壁纸归属宿主是正确语义），其余接口原样透传。</p>
 */
public class WallpaperManagerStub extends BinderInvocationStub {

    public static final String TAG = "WallpaperManagerStub";

    private static final String SERVICE_NAME = Context.WALLPAPER_SERVICE;

    public WallpaperManagerStub() {
        super(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected Object getWho() {
        IBinder binder = ServiceManager.getService.call(SERVICE_NAME);
        if (binder == null || IWallpaperManager.Stub.asInterface == null) {
            return null;
        }
        return IWallpaperManager.Stub.asInterface.call(binder);
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE_NAME);
    }

    @Override
    public boolean isBadEnv() {
        return IWallpaperManager.Stub.TYPE == null
                || IWallpaperManager.Stub.asInterface == null;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new CallingPackageHook("setWallpaper"));
        addMethodHook(new CallingPackageHook("getWallpaper"));
        addMethodHook(new CallingPackageHook("getWallpaperWithFeature"));
        addMethodHook(new CallingPackageHook("clearWallpaper"));
        addMethodHook(new CallingPackageHook("isWallpaperSupported"));
        addMethodHook(new CallingPackageHook("isSetWallpaperAllowed"));
        addMethodHook(new CallingPackageHook("setWallpaperComponentChecked"));
        addMethodHook(new CallingPackageHook("setDimensionHints"));
        addMethodHook(new CallingPackageHook("setDisplayPadding"));
    }

    /**
     * 把参数里的「callingPackage」换成宿主包名。
     *
     * <p>不直接扫全部 String：{@code setWallpaper(name, callingPackage, ...)} 的第一个参数是
     * 壁纸文件名，{@code getWallpaperWithFeature(callingPkg, callingFeatureId, ...)} 的第二个是
     * {code featureId}。规则是「把每个<b>等于已安装访客包名</b>的 String 换成宿主包名」，
     * 既精确又不会误伤文件名 / featureId。</p>
     */
    private static final class CallingPackageHook extends StaticMethodHook {

        private CallingPackageHook(String name) {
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
