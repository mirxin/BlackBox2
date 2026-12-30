/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
package xin.micro.blackbox.client.hook.delegate;

import android.app.Activity;
import android.app.Application;
import android.app.Fragment;
import android.app.Instrumentation;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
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

public final class AppInstrumentation extends InstrumentationDelegate implements IInjectHook {
    private static final String TAG = AppInstrumentation.class.getSimpleName();

    private static AppInstrumentation gDefault;

    public AppInstrumentation() {
    }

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

    @Override
    public void injectHook() {
        try {
            Instrumentation instrumentation = getCurrInstrumentation();
            if (instrumentation == this || checkInstrumentation(instrumentation))
                return;
            base = (Instrumentation) instrumentation;
            root = (Instrumentation) instrumentation;
            ActivityThread.mInstrumentation.set(BClient.mainThread(), this);
        } catch (Exception e) {
            Log.w(TAG, "injectHook failed", e);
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
        // 0xFFFFFFFF 不是有效资源包 ID，会崩主题 inflate。
        if ((themeId & 0xFF000000) == 0xFF000000) {
            return 0;
        }
        return themeId;
    }

    @Override
    public void callActivityOnCreate(Activity activity, Bundle icicle) {
        checkActivityCallback();
        Log.d(TAG, "callActivityOnCreate: " + activity.getClass().getName());
        ActivityInfo info = mirror.android.app.Activity.mActivityInfo.get(activity);
        ContextFixer.fix(activity);
        ActivityFixer.fix(activity);
        int themeId = resolveSafeThemeResourceId(info);
        if (themeId != 0) {
            activity.setTheme(themeId);
        } else {
            // 无显式主题时退回 AppCompat 主题，否则 AppCompat 控件工厂无法初始化。
            activity.setTheme(androidx.appcompat.R.style.Theme_AppCompat);
        }
        activity.setRequestedOrientation(info.screenOrientation);
        super.callActivityOnCreate(activity, icicle);
    }

    @Override
    public void callActivityOnResume(Activity activity) {
        super.callActivityOnResume(activity);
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
