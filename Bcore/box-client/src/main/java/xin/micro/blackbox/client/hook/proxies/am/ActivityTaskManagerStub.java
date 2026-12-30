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
package xin.micro.blackbox.client.hook.proxies.am;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** Hooks for IActivityTaskManager ("activity_task", Q+); hook implementations live in CommonStub. */
public final class ActivityTaskManagerStub {
    public static final String TAG = "ActivityTaskManager";

    private static final String DESCRIPTOR = "android.app.IActivityTaskManager";
    private static final String SERVICE = "activity_task";

    private ActivityTaskManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            // No activity_task before Q.
            Log.w(TAG, DESCRIPTOR + " unavailable; activity_task hooks stay un-installed");
            return;
        }
        try {
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, buildHooks()));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register the activity_task hooks", t);
        }
    }

    private static Map<String, BinderMethodHook> buildHooks() {
        final Map<String, BinderMethodHook> hooks = new HashMap<>();
        // Same hook classes as AM; ask-real must target activity_task.
        hooks.put("startActivity", new CommonStub.StartActivity(SERVICE, 3));
        hooks.put("startActivities", new CommonStub.StartActivities(SERVICE, 3));
        hooks.put("activityDestroyed", new CommonStub.ActivityDestroyed(SERVICE));
        hooks.put("activityResumed", new CommonStub.ActivityResumed(SERVICE));
        hooks.put("finishActivity", new CommonStub.FinishActivity(SERVICE));
        hooks.put("getCallingPackage", new CommonStub.GetCallingPackage(SERVICE));
        hooks.put("getCallingActivity", new CommonStub.GetCallingActivity(SERVICE));
        hooks.put("getTasks", new CommonStub.GetTasks(SERVICE));
        hooks.put("setTaskDescription", new CommonStub.SetTaskDescription(SERVICE));
        return hooks;
    }
}
