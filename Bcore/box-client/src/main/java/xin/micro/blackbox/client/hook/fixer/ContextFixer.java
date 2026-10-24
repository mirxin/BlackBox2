package xin.micro.blackbox.client.hook.fixer;

import android.content.Context;
import android.content.ContextWrapper;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;

import mirror.android.app.ContextImpl;
import mirror.android.app.ContextImplKitkat;
import mirror.android.content.ContentResolverJBMR2;
import xin.micro.blackbox.share.process.ProcessCore;


/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class ContextFixer {
    public static final String TAG = "ContextFixer";

    public static void fix(Context context) {
        try {
            int deep = 0;
            while (context instanceof ContextWrapper) {
                context = ((ContextWrapper) context).getBaseContext();
                deep++;
                if (deep >= 10) {
                    return;
                }
            }
            String hostPackageName = ProcessCore.getInstance().getHostPackageName();

            ContextImpl.mPackageManager.set(context, null);
            try {
                context.getPackageManager();
            } catch (Throwable e) {
                e.printStackTrace();
            }

            ContextImpl.mBasePackageName.set(context, hostPackageName);
            ContextImplKitkat.mOpPackageName.set(context, hostPackageName);
            // Android 12+ 的 ContextImpl#getOpPackageName() 不再读取 mOpPackageName，
            // 而是返回 mAttributionSource.getPackageName()。只改上面的旧字段时，虚拟应用
            // 仍会以虚拟包名作为 callingPackage 调用系统服务；Android 16 的
            // ActivityTaskManagerService 会因此抛出
            // "Permission Denial: package=xxx does not belong to uid=yyy"。
            fixAttributionSource(context, hostPackageName);

            ContentResolverJBMR2.mPackageName.set(context.getContentResolver(), hostPackageName);
        } catch (Exception e) {
            e.printStackTrace();
        }
    }

    /**
     * 把虚拟应用 Context 的 AttributionSource 包名替换为宿主包名。
     * <p>
     * AttributionSource 本身是只读的，优先使用它的 {@code withPackageName(String)} 生成一份
     * 新对象；部分 ROM 上该隐藏方法不可反射调用，此时退回到直接修改
     * {@code AttributionSourceState#packageName} 的方式。
     */
    private static void fixAttributionSource(Context context, String hostPackageName) {
        if (ContextImpl.mAttributionSource == null) {
            // Android 11 及以下没有该字段，getOpPackageName() 使用 mOpPackageName。
            return;
        }
        Object attributionSource = ContextImpl.mAttributionSource.get(context);
        if (attributionSource == null) {
            return;
        }

        try {
            Method withPackageName = attributionSource.getClass()
                    .getMethod("withPackageName", String.class);
            Object fixedSource = withPackageName.invoke(attributionSource, hostPackageName);
            if (fixedSource != null) {
                ContextImpl.mAttributionSource.set(context, fixedSource);
                return;
            }
        } catch (Throwable ignored) {
            // fall through：改用修改 state 的方式
        }

        try {
            Field stateField = attributionSource.getClass()
                    .getDeclaredField("mAttributionSourceState");
            stateField.setAccessible(true);
            Object state = stateField.get(attributionSource);
            if (state == null) {
                return;
            }
            Field packageNameField = state.getClass().getDeclaredField("packageName");
            packageNameField.setAccessible(true);
            packageNameField.set(state, hostPackageName);
        } catch (Throwable e) {
            Log.w(TAG, "unable to rewrite AttributionSource package name", e);
        }
    }
}
