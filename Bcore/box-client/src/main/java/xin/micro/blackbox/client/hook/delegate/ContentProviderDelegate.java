package xin.micro.blackbox.client.hook.delegate;

import android.net.Uri;
import android.os.Build;
import android.os.IInterface;
import android.util.ArrayMap;

import java.util.HashSet;
import java.util.Set;

import mirror.android.app.ActivityThread;
import mirror.android.app.IActivityManager;
import mirror.android.content.ContentProviderHolderOreo;
import mirror.android.providers.Settings;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.proxies.context.providers.ContentProviderStub;
import xin.micro.blackbox.client.hook.proxies.context.providers.SettingsProviderStub;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */

/**
 * 用于隔离虚拟 Provider 和真实 Provider
 * 简单解释：
 * 原始调用：虚拟微信 -> 系统Settings Provider
 * content://settings/system
 * 
 * Hook后：虚拟微信 -> 代理Provider -> 虚拟环境数据
 * content://settings/system -> 重定向到 -> 虚拟微信的私有数据
 */
// @formatter:off
public class ContentProviderDelegate {
    public static final String TAG = "ContentProviderDelegate";
    private static Set<String> injected = new HashSet<>();

    /**
     * 更新ContentProviderHolder中的ContentProvider实例
     * 将原始Provider替换为代理版本
     * 
     * @param holder ContentProviderHolder对象
     * @param auth   ContentProvider的authority（如"settings"）
     */
    public static void update(Object holder, String auth) {
        IInterface iInterface;
        if (BuildCompat.isOreo()) {
            iInterface = ContentProviderHolderOreo.provider.get(holder);
        } else {
            iInterface = IActivityManager.ContentProviderHolder.provider.get(holder);
        }

        if (ContentProviderStub.isWrapped(iInterface))
            return;
        // 说明：这里曾经有一个 ContentProviderDelegate 自己的 hook 化实现（构造器 +
        // getWho/inject/invoke/isBadEnv，整段继承 BinderInvocationStub），后来被下面这
        // 套 wrapper 取代了——真正的包名/AttributionSource 替换逻辑已经全部搬进
        // ContentProviderStub 和 SettingsProviderStub。那段代码一直是注释状态，
        // 现在确认不再恢复，已直接删除，避免误导后来人以为有第二套实现。
        //
        // 迁移后 wrapper 不再是 reflect.Proxy，而是真实 Binder 外壳（ProviderCallBridge），
        // 所以去重判定从 `instanceof Proxy` 改成 ContentProviderStub.isWrapped(...) ——
        // 它看 asBinder() 是不是 ProviderCallBridge，两种 provider 包装都算。
        IInterface vContentProvider;
        switch (auth) {
            case "settings":
                vContentProvider = SettingsProviderStub.wrap(iInterface, ProcessCore.getInstance().getHostPackageName());
                break;
            default:
                vContentProvider = ContentProviderStub.wrap(iInterface, ProcessCore.getInstance().getHostPackageName());
                break;
        }
        if (BuildCompat.isOreo()) {
            ContentProviderHolderOreo.provider.set(holder, vContentProvider);
        } else {
            IActivityManager.ContentProviderHolder.provider.set(holder, vContentProvider);
        }
    }

    public static void init() {
        clearSettingProvider();

        ProcessCore.getInstance().getContext().getContentResolver().call(Uri.parse("content://settings"), "", null, null);
        Object activityThread = BClient.mainThread();
        ArrayMap<Object, Object> map = (ArrayMap<Object, Object>) ActivityThread.mProviderMap.get(activityThread);

        for (Object value : map.values()) {
            String[] names = ActivityThread.ProviderClientRecordP.mNames.get(value);
            if (names == null || names.length <= 0) {
                continue;
            }
            String providerName = names[0];
            if (!injected.contains(providerName)) {
                injected.add(providerName);
                final IInterface iInterface = ActivityThread.ProviderClientRecordP.mProvider.get(value);
                // 与 update() 保持一致：已经是我们自己的代理就不要再包一层，否则每次
                // init 都会在 Proxy 外面再套一个 Proxy，调用链越走越长。
                if (ContentProviderStub.isWrapped(iInterface))
                    continue;
                ActivityThread.ProviderClientRecordP.mProvider.set(value, ContentProviderStub.wrap(iInterface, ProcessCore.getInstance().getHostPackageName()));
                ActivityThread.ProviderClientRecordP.mNames.set(value, new String[]{providerName});
            }
        }
    }

    public static void clearSettingProvider() {
        Object cache;
        cache = Settings.System.sNameValueCache.get();
        if (cache != null) {
            clearContentProvider(cache);
        }
        cache = Settings.Secure.sNameValueCache.get();
        if (cache != null) {
            clearContentProvider(cache);
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR1 && Settings.Global.TYPE != null) {
            cache = Settings.Global.sNameValueCache.get();
            if (cache != null) {
                clearContentProvider(cache);
            }
        }
    }

    private static void clearContentProvider(Object cache) {
        if (BuildCompat.isOreo()) {
            Object holder = Settings.NameValueCacheOreo.mProviderHolder.get(cache);
            if (holder != null) {
                Settings.ContentProviderHolder.mContentProvider.set(holder, null);
            }
        } else {
            Settings.NameValueCache.mContentProvider.set(cache, null);
        }
    }
}

// @formatter:on