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
