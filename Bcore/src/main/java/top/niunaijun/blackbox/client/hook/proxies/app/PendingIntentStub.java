package top.niunaijun.blackbox.client.hook.proxies.app;

import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;

import java.lang.reflect.Method;

import top.niunaijun.blackbox.client.hook.ClassInvocationStub;
import top.niunaijun.blackbox.client.hook.MethodHook;

/**
 * Hook PendingIntent to fix flags for low targetSdk apps
 */
public class PendingIntentStub extends ClassInvocationStub {

    @Override
    protected Object getWho() {
        return PendingIntent.class;
    }

    @Override
    protected void inject(Object base, Object proxy) {
        // No need to inject for static methods
    }

    @Override
    protected void onBindMethod() {
        addMethodHook(new GetActivity());
        addMethodHook(new GetBroadcast());
        addMethodHook(new GetService());
        addMethodHook(new GetForegroundService());
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    static class GetActivity extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getActivity";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            // Fix flags parameter
            fixPendingIntentFlags(args);
            return method.invoke(who, args);
        }
    }

    static class GetBroadcast extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getBroadcast";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            // Fix flags parameter
            fixPendingIntentFlags(args);
            return method.invoke(who, args);
        }
    }

    static class GetService extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getService";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            // Fix flags parameter
            fixPendingIntentFlags(args);
            return method.invoke(who, args);
        }
    }

    static class GetForegroundService extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getForegroundService";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            // Fix flags parameter
            fixPendingIntentFlags(args);
            return method.invoke(who, args);
        }
    }

    private static void fixPendingIntentFlags(Object[] args) {
        if (args.length >= 4) { // Context, requestCode, Intent, flags
            Object flagsObj = args[3];
            if (flagsObj instanceof Integer) {
                int flags = (int) flagsObj;
                // Check if FLAG_IMMUTABLE or FLAG_MUTABLE is set
                if ((flags & 0x06000000) == 0) {
                    // Neither is set, add FLAG_IMMUTABLE (0x04000000)
                    flags |= 0x04000000;
                    args[3] = flags;
                }
            }
        }
    }
}