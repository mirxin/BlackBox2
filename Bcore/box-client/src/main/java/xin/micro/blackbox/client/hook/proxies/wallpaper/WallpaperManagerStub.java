package xin.micro.blackbox.client.hook.proxies.wallpaper;

import android.content.Context;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.AidlParcelCodec;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;

/**
 * 壁纸服务（{@code IWallpaperManager}），走 native binder 拦截。
 *
 * <p>之前访客一调壁纸相关接口就带着访客包名落到系统：</p>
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
 * <p>这里把 callingPackage 换成宿主包名（访客本来就在宿主 uid 下运行，壁纸归属宿主是正确语义），
 * 改写后<b>自己问一次真实服务</b> —— native 拦截不能「改参数后放行」（未认领时转发的就是调用方
 * 原始 Parcel，契约 §1）。</p>
 *
 * <h3>out 参数（契约 §6.3，本类必须有）</h3>
 *
 * <p>{@code getWallpaper} / {@code getWallpaperWithFeature} / {@code setWallpaper} 各有一个
 * {@code out Bundle}。AIDL 的 out 参数<b>不在 data 里</b>（Stub 侧造空对象），按「全部 in」
 * 解码会从错位处继续往下、末尾校验失败，整条 hook 静默失效。方向表按
 * {@code frameworks/base/core/java/android/app/IWallpaperManager.aidl:48-76} 逐位写全：</p>
 *
 * <pre>
 * setWallpaper(String name, String callingPackage, in Rect cropHint, boolean allowBackup,
 *              out Bundle extras, int which, IWallpaperManagerCallback completion, int userId)
 *              → IN IN IN IN OUT IN IN IN
 * getWallpaper(String callingPkg, IWallpaperManagerCallback cb, int which,
 *              out Bundle outParams, int userId)
 *              → IN IN IN OUT IN
 * getWallpaperWithFeature(String callingPkg, String callingFeatureId, IWallpaperManagerCallback cb,
 *              int which, out Bundle outParams, int userId)
 *              → IN IN IN IN OUT IN
 * </pre>
 *
 * <p>写 reply 时 {@code writeResult} 会按方向表把这几个 Bundle 用带 presence 的
 * {@code writeTypedObject} 形式写回，与 Stub 生成的顺序一致。</p>
 *
 * <h3>callingPackage 的识别方式（保持旧语义）</h3>
 *
 * <p>不直接扫全部 String：{@code setWallpaper} 的第 0 个参数是壁纸文件名，
 * {@code getWallpaperWithFeature} 的第 1 个是 {@code featureId}。规则仍是「把每个<b>等于已安装
 * 访客包名</b>的 String 换成宿主包名」，既精确又不会误伤文件名 / featureId。</p>
 */
public final class WallpaperManagerStub {

    private static final String TAG = "WallpaperManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 IWallpaperManager.aidl。
     */
    private static final String DESCRIPTOR = "android.app.IWallpaperManager";

    /**
     * {@code ServiceManager} 里的名字。
     */
    private static final String SERVICE = Context.WALLPAPER_SERVICE;

    private WallpaperManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; wallpaper hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("setWallpaper", new CallingPackageHook("setWallpaper"));
            hooks.put("getWallpaper", new CallingPackageHook("getWallpaper"));
            hooks.put("getWallpaperWithFeature", new CallingPackageHook("getWallpaperWithFeature"));
            hooks.put("clearWallpaper", new CallingPackageHook("clearWallpaper"));
            hooks.put("isWallpaperSupported", new CallingPackageHook("isWallpaperSupported"));
            hooks.put("isSetWallpaperAllowed", new CallingPackageHook("isSetWallpaperAllowed"));
            hooks.put("setWallpaperComponentChecked",
                    new CallingPackageHook("setWallpaperComponentChecked"));
            hooks.put("setDimensionHints", new CallingPackageHook("setDimensionHints"));
            hooks.put("setDisplayPadding", new CallingPackageHook("setDisplayPadding"));

            final Map<String, int[]> outParams = new HashMap<>();
            outParams.put("setWallpaper", new int[]{
                    AidlParcelCodec.DIR_IN,    // String name
                    AidlParcelCodec.DIR_IN,    // String callingPackage
                    AidlParcelCodec.DIR_IN,    // Rect cropHint
                    AidlParcelCodec.DIR_IN,    // boolean allowBackup
                    AidlParcelCodec.DIR_OUT,   // out Bundle extras
                    AidlParcelCodec.DIR_IN,    // int which
                    AidlParcelCodec.DIR_IN,    // IWallpaperManagerCallback completion
                    AidlParcelCodec.DIR_IN,    // int userId
            });
            outParams.put("getWallpaper", new int[]{
                    AidlParcelCodec.DIR_IN,    // String callingPkg
                    AidlParcelCodec.DIR_IN,    // IWallpaperManagerCallback cb
                    AidlParcelCodec.DIR_IN,    // int which
                    AidlParcelCodec.DIR_OUT,   // out Bundle outParams
                    AidlParcelCodec.DIR_IN,    // int userId
            });
            outParams.put("getWallpaperWithFeature", new int[]{
                    AidlParcelCodec.DIR_IN,    // String callingPkg
                    AidlParcelCodec.DIR_IN,    // String callingFeatureId
                    AidlParcelCodec.DIR_IN,    // IWallpaperManagerCallback cb
                    AidlParcelCodec.DIR_IN,    // int which
                    AidlParcelCodec.DIR_OUT,   // out Bundle outParams
                    AidlParcelCodec.DIR_IN,    // int userId
            });

            NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                    DESCRIPTOR, interfaceClass, hooks, outParams));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register wallpaper hooks", t);
        }
    }

    /**
     * 把参数里「等于已安装访客包名」的 String 换成宿主包名，再问真实服务。
     */
    static final class CallingPackageHook extends BinderMethodHook {

        private final String methodName;

        CallingPackageHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                final String host = ClientCore.getInstance().getHostPackageName();
                for (int i = 0; i < args.length; i++) {
                    if (!(args[i] instanceof String)) {
                        continue;
                    }
                    final String value = (String) args[i];
                    if (value.equals(host)) {
                        continue;
                    }
                    if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                        args[i] = host;
                    }
                }
            }
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        /**
         * 有 {@code void} 方法（{@code setWallpaperComponentChecked} / {@code setDimensionHints} /
         * {@code setDisplayPadding} / {@code clearWallpaper}）也有「正确答案是 null / false」的
         * 查询，而改写必须生效：一律声明「返回 null 也算已处理」，否则 {@code dispatch} 会把
         * 它判成「不认领」并退回带访客包名的原始转发（契约 §6.1）。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
