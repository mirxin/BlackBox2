package xin.micro.blackbox.client.hook.delegate;

import android.app.Activity;
import android.app.Application;
import android.app.Fragment;
import android.app.Instrumentation;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.os.UserHandle;
import android.util.Log;

import java.lang.reflect.Field;

import mirror.android.app.ActivityThread;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.HookManager;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.client.hook.fixer.ActivityFixer;
import xin.micro.blackbox.client.hook.fixer.ContextFixer;
import xin.micro.blackbox.client.hook.proxies.app.HCallbackStub;
import xin.micro.blackbox.client.arthook.QQHacker;
// import xin.micro.blackbox.utils.HackAppUtils;

/**
 * @author Lody
 */
public final class AppInstrumentation extends InstrumentationDelegate implements IInjectHook {

    private static final String TAG = AppInstrumentation.class.getSimpleName();

    private static AppInstrumentation gDefault;

    public static AppInstrumentation get() {
        if (gDefault == null) {
            synchronized (AppInstrumentation.class) {
                if (gDefault == null) {
                    gDefault = new AppInstrumentation();
                }
            }
        }
        return gDefault;
    }

    public AppInstrumentation() {
    }

    //AddInject核心方法 可理解runOnVirtualApplication
    @Override
    public void injectHook() {
        try {
            Instrumentation mInstrumentation = getCurrInstrumentation();
            if (mInstrumentation == this || checkInstrumentation(mInstrumentation))
                return;
            base = (Instrumentation) mInstrumentation;
            root = (Instrumentation) mInstrumentation;
            ActivityThread.mInstrumentation.set(BClient.mainThread(), this);
        } catch (Exception e) {
            e.printStackTrace();
        }
    }

    private Instrumentation getCurrInstrumentation() {
        Object currentActivityThread = BClient.mainThread();
        return ActivityThread.mInstrumentation.get(currentActivityThread);
    }

    @Override
    public boolean isBadEnv() {
        return !checkInstrumentation(getCurrInstrumentation());
    }

    private boolean checkInstrumentation(Instrumentation instrumentation) {
        if (instrumentation instanceof AppInstrumentation) {
            return true;
        }
        Class<?> clazz = instrumentation.getClass();
        if (Instrumentation.class.equals(clazz)) {
            return false;
        }
        do {
            Field[] fields = clazz.getDeclaredFields();
            if (fields != null) {
                for (Field field : fields) {
                    if (Instrumentation.class.isAssignableFrom(field.getType())) {
                        field.setAccessible(true);
                        Object obj;
                        try {
                            obj = field.get(instrumentation);
                        } catch (IllegalAccessException e) {
                            return false;
                        }
                        if ((obj instanceof AppInstrumentation)) {
                            return true;
                        }
                    }
                }
            }
            clazz = clazz.getSuperclass();
        } while (!Instrumentation.class.equals(clazz));
        return false;
    }

    private void checkActivityCallback() {
        HookManager.get().checkEnv(HCallbackStub.class);
    }

    @Override
    public Application newApplication(ClassLoader cl, String className, Context context) throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        ContextFixer.fix(context);
        // 这里曾调用 loadXposed（老版本 VirtualApp 的 Xposed 装载点）。现在统一由
        // BClient.handleBindApplication 在 makeApplication 之前调 XposedSupport.install()：
        // 本方法会被 LoadedApk.makeApplication 调用，那时 Xposed 模块的
        // handleLoadPackage 已经执行完毕，再挂 hook 就晚了。
        return super.newApplication(cl, className, context);
    }

    private int resolveSafeThemeResourceId(ActivityInfo info) {
        if (info == null) {
            return 0;
        }
        int themeId = info.theme;
        if (themeId == 0) {
            return 0;
        }
        // Resource IDs from a bogus/host-resolved theme can show up as 0xFFFFFFFF,
        // which is not a valid Android resource package ID. Those IDs crash the theme
        // inflation path before AppCompat can create the widget factory.
        if ((themeId & 0xFF000000) == 0xFF000000) {
            return 0;
        }
        return themeId;
    }

    @Override
    public void callActivityOnCreate(Activity activity, Bundle icicle) {
        // QQHacker.enableQQLogOutput(activity.getPackageName(), activity.getClassLoader());
        checkActivityCallback();
        Log.d(TAG, "callActivityOnCreate: " + activity.getClass().getName());
        ActivityInfo info = mirror.android.app.Activity.mActivityInfo.get(activity);
        ContextFixer.fix(activity);
        ActivityFixer.fix(activity);
        int themeId = resolveSafeThemeResourceId(info);
        if (themeId != 0) {
            activity.setTheme(themeId);
        } else {
            // Some guest apps rely on AppCompat widgets but do not resolve an explicit theme.
            // Falling back to the plain Android default theme breaks these views; use an
            // AppCompat theme so the widget factory can initialize correctly.
            activity.setTheme(androidx.appcompat.R.style.Theme_AppCompat);
        }
        activity.setRequestedOrientation(info.screenOrientation);
        super.callActivityOnCreate(activity, icicle);
    }

    @Override
    public void callActivityOnResume(Activity activity) {
        super.callActivityOnResume(activity);
    }

    private boolean isOrientationLandscape(int requestedOrientation) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR2) {
            return (requestedOrientation == ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE)
                    || (requestedOrientation == ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE)
                    || (requestedOrientation == ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE)
                    || (requestedOrientation == ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE);
        } else {
            return (requestedOrientation == ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE)
                    || (requestedOrientation == ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE)
                    || (requestedOrientation == ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE);
        }
    }

    @Override
    public void callActivityOnDestroy(Activity activity) {
        super.callActivityOnDestroy(activity);
    }

    @Override
    public void callActivityOnPause(Activity activity) {
        super.callActivityOnPause(activity);
    }


    @Override
    public void callApplicationOnCreate(Application app) {
        checkActivityCallback();
        super.callApplicationOnCreate(app);
    }

    @Override
    public ActivityResult execStartActivity(Context context, IBinder iBinder, IBinder iBinder2, Activity activity, Intent intent, int i, Bundle bundle) throws Throwable {
        return super.execStartActivity(context, iBinder, iBinder2, activity, intent, i, bundle);
    }

    @Override
    public ActivityResult execStartActivity(Context context, IBinder iBinder, IBinder iBinder2, String str, Intent intent, int i, Bundle bundle) throws Throwable {
        return super.execStartActivity(context, iBinder, iBinder2, str, intent, i, bundle);
    }

    @Override
    public ActivityResult execStartActivity(Context context, IBinder iBinder, IBinder iBinder2, Fragment fragment, Intent intent, int i) throws Throwable {
        return super.execStartActivity(context, iBinder, iBinder2, fragment, intent, i);
    }

    @Override
    public ActivityResult execStartActivity(Context context, IBinder iBinder, IBinder iBinder2, Activity activity, Intent intent, int i) throws Throwable {
        return super.execStartActivity(context, iBinder, iBinder2, activity, intent, i);
    }

    @Override
    public ActivityResult execStartActivity(Context context, IBinder iBinder, IBinder iBinder2, Fragment fragment, Intent intent, int i, Bundle bundle) throws Throwable {
        return super.execStartActivity(context, iBinder, iBinder2, fragment, intent, i, bundle);
    }

    @Override
    public ActivityResult execStartActivity(Context context, IBinder iBinder, IBinder iBinder2, Activity activity, Intent intent, int i, Bundle bundle, UserHandle userHandle) throws Throwable {
        return super.execStartActivity(context, iBinder, iBinder2, activity, intent, i, bundle, userHandle);
    }

    public Activity newActivity(ClassLoader cl, String className, Intent intent) throws InstantiationException, IllegalAccessException, ClassNotFoundException {
        try {
            return super.newActivity(cl, className, intent);
        } catch (ClassNotFoundException e) {
            return root.newActivity(cl, className, intent);
        }
    }

}
