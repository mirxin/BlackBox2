package xin.micro.blackbox.client.newhook.hooks.app;

import android.app.PendingIntent;
import android.content.Intent;
import android.os.Bundle;
import android.util.Log;

import java.lang.reflect.Method;

import top.canyie.pine.Pine;
import top.canyie.pine.callback.MethodHook;

/**
 * 使用 PineCore 框架 hook PendingIntent 的创建方法
 * 自动修补 Android 12+ 所需的 FLAG_IMMUTABLE/FLAG_MUTABLE
 * @author Micro(mail@micro.xin)
 */
public class PendingIntentHook {
    private static final String TAG = "PendingIntentHook";

    public static void register() {
        try {
            Log.i(TAG, "Registering PendingIntent hooks...");

            //通过hook 5个PendingIntent的创建 手动修复flags
            hookGetActivity();// hook PendingIntent.getActivity 系列方法
            hookGetService();// hook PendingIntent.getService 系列方法
            hookGetBroadcast();// hook PendingIntent.getBroadcast 系列方法
            hookGetActivities();// hook PendingIntent.getActivities 系列方法
            if (android.os.Build.VERSION.SDK_INT >= 29) {
                hookGetForegroundService();// hook PendingIntent.getForegroundService 系列方法 (API 29+)
            }

            Log.i(TAG, "All PendingIntent hooks registered successfully");
        } catch (Throwable e) {
            Log.e(TAG, "Failed to register PendingIntent hooks", e);
        }
    }

    /**
     * Hook Imip
     */
    private static void hookGetActivity() {
        // PendingIntent.getActivity(Context context, int requestCode, Intent intent,
        // int flags)
        try {
            Method method = PendingIntent.class.getDeclaredMethod("getActivity",
                    android.content.Context.class, int.class, Intent.class, int.class);
            Pine.hook(method, new PendingIntentFlagsHook());
        } catch (NoSuchMethodException ignored) {
        }

        // PendingIntent.getActivity(Context context, int requestCode, Intent intent,
        // int flags, Bundle options)
        try {
            Method method = PendingIntent.class.getDeclaredMethod("getActivity",
                    android.content.Context.class, int.class, Intent.class, int.class, Bundle.class);
            Pine.hook(method, new PendingIntentFlagsHook());
        } catch (NoSuchMethodException ignored) {
        }
    }

    private static void hookGetService() {
        // PendingIntent.getService(Context context, int requestCode, Intent intent, int
        // flags)
        try {
            Method method = PendingIntent.class.getDeclaredMethod("getService",
                    android.content.Context.class, int.class, Intent.class, int.class);
            Pine.hook(method, new PendingIntentFlagsHook());
        } catch (NoSuchMethodException ignored) {
        }

        // PendingIntent.getService(Context context, int requestCode, Intent intent, int
        // flags, Bundle options)
        try {
            Method method = PendingIntent.class.getDeclaredMethod("getService",
                    android.content.Context.class, int.class, Intent.class, int.class, Bundle.class);
            Pine.hook(method, new PendingIntentFlagsHook());
        } catch (NoSuchMethodException ignored) {
        }
    }

    private static void hookGetBroadcast() {
        // PendingIntent.getBroadcast(Context context, int requestCode, Intent intent,
        // int flags)
        try {
            Method method = PendingIntent.class.getDeclaredMethod("getBroadcast",
                    android.content.Context.class, int.class, Intent.class, int.class);
            Pine.hook(method, new PendingIntentFlagsHook());
        } catch (NoSuchMethodException ignored) {
        }

        // PendingIntent.getBroadcast(Context context, int requestCode, Intent intent,
        // int flags, Bundle options)
        try {
            Method method = PendingIntent.class.getDeclaredMethod("getBroadcast",
                    android.content.Context.class, int.class, Intent.class, int.class, Bundle.class);
            Pine.hook(method, new PendingIntentFlagsHook());
        } catch (NoSuchMethodException ignored) {
        }
    }

    private static void hookGetActivities() {
        // PendingIntent.getActivities(Context context, int requestCode, Intent[]
        // intents, int flags)
        try {
            Method method = PendingIntent.class.getDeclaredMethod("getActivities",
                    android.content.Context.class, int.class, Intent[].class, int.class);
            Pine.hook(method, new PendingIntentFlagsHook());
        } catch (NoSuchMethodException ignored) {
        }

        // PendingIntent.getActivities(Context context, int requestCode, Intent[]
        // intents, int flags, Bundle options)
        try {
            Method method = PendingIntent.class.getDeclaredMethod("getActivities",
                    android.content.Context.class, int.class, Intent[].class, int.class, Bundle.class);
            Pine.hook(method, new PendingIntentFlagsHook());
        } catch (NoSuchMethodException ignored) {
        }
    }

    private static void hookGetForegroundService() {
        // PendingIntent.getForegroundService(Context context, int requestCode, Intent
        // intent, int flags)
        try {
            Method method = PendingIntent.class.getDeclaredMethod("getForegroundService",
                    android.content.Context.class, int.class, Intent.class, int.class);
            Pine.hook(method, new PendingIntentFlagsHook());
        } catch (NoSuchMethodException ignored) {
        }

        // PendingIntent.getForegroundService(Context context, int requestCode, Intent
        // intent, int flags, Bundle options)
        try {
            Method method = PendingIntent.class.getDeclaredMethod("getForegroundService",
                    android.content.Context.class, int.class, Intent.class, int.class, Bundle.class);
            Pine.hook(method, new PendingIntentFlagsHook());
        } catch (NoSuchMethodException ignored) {
        }
    }

    /**
     * PendingIntent flags fix Hook
     */
    public static class PendingIntentFlagsHook extends MethodHook {
        @Override
        public void beforeCall(Pine.CallFrame callFrame) throws Throwable {
            // The flags parameter is usually the last int type parameter
            int flagsIndex = -1;

            // 从后往前找 int 类型的参数
            for (int i = callFrame.args.length - 1; i >= 0; i--) {
                if (callFrame.args[i] instanceof Integer) {
                    flagsIndex = i;
                    break;
                }
            }

            if (flagsIndex >= 0) {
                int flags = (Integer) callFrame.args[flagsIndex];
                int originalFlags = flags;

                // 针对 Android 12+ (API 31+) 修复 flags
                if (android.os.Build.VERSION.SDK_INT >= 31) {
                    // 检查是否没有设置必需的 immutable/mutable flag
                    if ((flags & PendingIntent.FLAG_IMMUTABLE) == 0 &&
                            (flags & PendingIntent.FLAG_MUTABLE) == 0) {

                        // 默认添加 FLAG_IMMUTABLE
                        flags |= PendingIntent.FLAG_IMMUTABLE;

                        Log.i(TAG, "[Pine] Fixed PendingIntent flags: 0x" + Integer.toHexString(originalFlags) +
                                " -> 0x" + Integer.toHexString(flags) + " for " + callFrame.method.getName());

                        callFrame.args[flagsIndex] = flags;
                    }
                }
            }
        }

        @Override
        public void afterCall(Pine.CallFrame callFrame) throws Throwable {
            // 不需要后处理
        }
    }
}
